#!/usr/bin/env python3
"""UV-5R Mini dump doctor: back up the radio's flash, then flash it so the loader's last check passes (error 0x88).

A step-by-step GUI with a log that says what to do next, in Bulgarian or English:

  1. ESP32: program the key sender (tools/jl_usbkey), wire it, listen to it.
  2. Dump: find the BR23 UBOOT1.00 disk, read the 1 MB internal flash twice with jl-uboot-tool and compare.
  3. Analysis: walk the flash areas the way the update loader does (tools/jl_chain.py) and say whether an
     ordinary full flash would end in 0x88 on this radio.
  4. Build: an Open .ufw (or stock back) whose last bytes, over the tone area, match this radio (match_image).
  5. Rehearsal: the emulated radio, started from the dump, with the loader's check: the ordinary image and
     the matched one.
  6. Flash: the matched image over the cable, only after it passed the rehearsal.

  python tools/uv5r_dump_doctor.py                                   # GUI
  python tools/uv5r_dump_doctor.py analyze DUMP [--stock S.ufw]
  python tools/uv5r_dump_doctor.py build --dump D --stock S.ufw (--firmware F | --to-stock) -o OUT.ufw [--emu]

Nothing here has run on a radio yet. The loader model comes from its disassembly (docs/RE-NOTES.md). A dump made
before the first flash is the one to use: after a flash, the bytes over the tone area are the file's, not the
factory's.
"""
import argparse
import ctypes
import datetime
import json
import os
import queue
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import jl_chain as jc  # noqa: E402
import uv5r_flasher as uf  # noqa: E402

SETTINGS = os.path.join(os.path.expanduser('~'), '.uv5r_dump_doctor.json')
BACKUPS = os.path.join(ROOT, 'firmware', 'backups')
JLTOOL = os.path.join(os.path.dirname(ROOT), 'jl-uboot-tool', 'jluboottool.py')
PATCHES = os.path.join(ROOT, 'web', 'vendor', 'mm9pdy')
TO_STOCK = {'nrf': 'uv5rmini-fw-to-stock-nrf-v0.27-hw1.7-1.1.0.patch.json',
            'nrfb': 'uv5rmini-fw-to-stock-nrfb-v0.04-hw1.7-1.0.0.patch.json',
            'nrfb05': 'uv5rmini-fw-to-stock-nrfb-v0.05-hw1.7-1.1.2.patch.json'}

# ESP32 boards for tools/jl_usbkey: env, D+ pin, D- pin, button, LED
BOARDS = [
    ('ESP32-C3 Super Mini', 'c3_supermini', 'GPIO4', 'GPIO5', 'BOOT', 'синя / blue'),
    ('Seeed XIAO ESP32-C3', 'xiao_esp32c3', 'D2 (GPIO4)', 'D3 (GPIO5)', 'B', '-'),
    ('LOLIN C3 Pico', 'lolin_c3_pico', 'GPIO4', 'GPIO5', 'BOOT (9)', '-'),
    ('ESP32 dev module', 'esp32dev', 'GPIO25', 'GPIO26', 'BOOT', 'синя / blue'),
]

LANG = ['bg']


def L(bg, en):
    return bg if LANG[0] == 'bg' else en


STRATEGY_TEXT = {
    'none': ("Обикновеният файл минава проверката на loader-а за това радио. Нищо не се променя.",
             "The ordinary file passes the loader's check on this radio. Nothing is changed."),
    'own': ("Последните байтове, които кабелът пише върху областта tone, са взети от твоя dump: заглавието и данните "
            "след него остават точно каквито са от завода.",
            "The last bytes the cable writes over the tone area come from your dump: the header and the data after it "
            "stay exactly as the factory left them."),
    'reseal': ("Заглавието на tone получава CRC на данните, които това радио реално има. Всичко след него остава от "
               "завода.",
               "The tone header gets the CRC of the data this radio really has. Everything after it stays as the "
               "factory left it."),
    'reseal-last': ("Заглавието на tone получава CRC на данните, които радиото реално има, и е отбелязано като "
                    "последна област: областите след него в това радио не минават проверката.",
                    "The tone header gets the CRC of the data the radio really has and is marked as the last area: "
                    "the areas after it on this radio don't pass the check."),
}


def strategy_text(s):
    bg, en = STRATEGY_TEXT[s]
    return L(bg, en)


def is_admin():
    if os.name != 'nt':
        return os.geteuid() == 0 if hasattr(os, 'geteuid') else False
    try:
        return bool(ctypes.windll.shell32.IsUserAnAdmin())
    except Exception:  # noqa: BLE001
        return False


def find_br23():
    """[(device, description)] of disks that look like the chip's ROM download mode (BR23 UBOOT1.00)."""
    out = []
    if os.name == 'nt':
        ps = ("Get-CimInstance Win32_DiskDrive | Where-Object { $_.PNPDeviceID -like '*BR23*' -or $_.Model -like "
              "'*UBOOT*' } | ForEach-Object { $_.DeviceID + '|' + $_.Model }")
        try:
            r = subprocess.run(['powershell', '-NoProfile', '-Command', ps], capture_output=True, text=True,
                               timeout=30)
            for line in r.stdout.splitlines():
                if '|' in line:
                    d, m = line.strip().split('|', 1)
                    out.append((d, m))
        except Exception:  # noqa: BLE001
            pass
    else:
        base = '/sys/block'
        for d in sorted(os.listdir(base)) if os.path.isdir(base) else []:
            txt = ''
            for f in ('device/vendor', 'device/model'):
                try:
                    txt += open(os.path.join(base, d, f)).read().strip() + ' '
                except OSError:
                    pass
            if 'BR23' in txt or 'UBOOT' in txt:
                out.append(('/dev/' + d, txt.strip()))
    return out


def load_stock(path):
    stock = open(path, 'rb').read()
    k = uf.kind_of_stock(stock)
    if k is None:
        raise ValueError(L('%s не е стоков .ufw файл на UV-5R Mini (SHA-256 не съвпада)',
                           '%s is not a stock UV-5R Mini .ufw (SHA-256 does not match)') % os.path.basename(path))
    return stock, k


def stock_flash(stock):
    _, f = uf.ufw_files(stock)
    o, n, _ = f['flash.bin']
    return stock[o:o + n]


def to_stock_image(stock, k):
    """MM9PDY's to-stock image for the kind: the stock file with its loader (as the GUI flasher's 'Stock')."""
    from ufwpatch import apply_patch
    name = TO_STOCK.get(k if k != 'nrfhw10' else 'nrf')
    with open(os.path.join(PATCHES, name), encoding='utf-8') as f:
        img = apply_patch(json.load(f), stock)
    return img, 'stock %s' % uf.KINDS[k]['stockName'], uf.check_image(img, stock, k, pinned_patch=True)


def prepare(dump, stock_path, fw_path=None):
    """(ordinary image, name, checks, kind, match result). fw_path None = stock back."""
    stock, k = load_stock(stock_path)
    if fw_path:
        img, name, checks = uf.load_firmware(stock_path, fw_path, k)
    else:
        img, name, checks = to_stock_image(stock, k)
    m = jc.match_image(img, dump) if all(ok for _, ok, _ in checks) else None
    if m and m['ok'] and m['strategy'] != 'none' and not jc.verify_matched(img, m['image'], m['tail_at']):
        raise ValueError('internal: the matched image changes more than the tone tail')
    return img, name, checks, k, m


def rehearse(dump, stock, k, img, log=lambda s: None):
    """Flash img into an emulated radio that starts from the dump and runs the loader's check. (ok, message, chain)"""
    radio = uf.EmuRadio(stock, k, flash=dump, loader_check=True)
    radio.keys_update = True
    radio.log = log
    ok, msg = uf.flash_radio(uf.EmuLink(radio), img, log)
    time.sleep(0.2)
    return ok, msg, jc.verify_chain(radio.flash)


# ---------------------------------------------------------------------------------------------------- reports
def chain_rows(chain):
    rows = []
    for e in chain['entries']:
        state = 'ok' if e['header_ok'] and e['data_ok'] else ('0x85' if not e['header_ok'] else '0x88')
        rows.append(('0x%05X' % e['addr'], e['name'] or '?', '%d' % e['length'],
                     '%04X' % e['crc'], '-' if e['calc'] is None else '%04X' % e['calc'],
                     L('да', 'yes') if e['last'] else '', state))
    return rows


def analysis_lines(rep, ordinary=None):
    """[(level, text)] for an analyze() report; ordinary: the to-stock image's match result, if a stock was given."""
    out = []
    for lvl, t in rep['problems']:
        out.append(('err', t))
    if not rep['size_ok']:
        return out
    ch = rep['chain']
    names = ', '.join(e['name'] for e in ch['entries'])
    if ch['ok']:
        out.append(('ok', L('Фабричната верига от области минава проверката: %s.', 'The factory chain of areas passes '
                            'the check: %s.') % names))
    else:
        out.append(('warn', L('Фабричната верига не минава: %s. Области: %s.', 'The factory chain fails: %s. '
                              'Areas: %s.') % (ch['why'], names)))
    if rep['tone_addr'] is not None:
        out.append(('info', L('Заглавието след приложението (tone) е на 0x%X; кабелът пише до 0x7C000.',
                              'The header after the app (tone) is at 0x%X; the cable writes up to 0x7C000.')
                    % rep['tone_addr']))
    if rep['stock_same'] is True:
        out.append(('ok', L('Фърмуерът в паметта (0x1000 до tone) е точно стоковият файл: dump-ът е от преди първото '
                            'флашване.', 'The firmware in flash (0x1000 up to tone) is exactly the stock file: the dump '
                            'is from before the first flash.')))
    elif rep['stock_same'] is False:
        out.append(('warn', L('Фърмуерът в паметта се различава от стоковия файл от 0x%X: радиото вече е флашвано или '
                              'стоковият файл е друга версия. Тогава байтовете над tone може да не са фабричните.',
                              'The firmware in flash differs from the stock file from 0x%X: the radio has been '
                              'flashed, or the stock file is another version. Then the bytes over tone may not be the '
                              'factory\'s.') % rep['stock_diff_at']))
    if rep.get('tail_same') is False:
        out.append(('warn', L('Байтовете над tone (до 0x7C000) в радиото се различават от тези във файла. Обикновено '
                              'флашване ги заменя с файловите.', 'The bytes over tone (up to 0x7C000) in the radio '
                              'differ from the file\'s. An ordinary flash replaces them with the file\'s.')))
    elif rep.get('tail_same') is True:
        out.append(('info', L('Байтовете над tone са същите като във файла.', 'The bytes over tone are the same as in '
                              'the file.')))
    if ordinary is not None:
        o = ordinary['ordinary']
        if o['ok']:
            out.append(('ok', L('Обикновено флашване със стоковия файл би минало проверката на това радио.',
                                'An ordinary flash with the stock file would pass the check on this radio.')))
        else:
            out.append(('warn', L('Обикновено флашване би завършило с 0x%02X: %s.', 'An ordinary flash would end in '
                                  '0x%02X: %s.') % (o['code'] or 0, o['why'])))
            if ordinary['ok']:
                out.append(('ok', L('Поправка от dump-а е възможна (%s).', 'A fix from the dump is possible (%s).')
                            % ordinary['strategy']))
            else:
                out.append(('err', L('Нито една поправка не минава: %s', 'No fix passes: %s') % ordinary['why']))
    return out


# -------------------------------------------------------------------------------------------------------- CLI
def cli(argv):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--lang', choices=('bg', 'en'), default='en')
    sub = ap.add_subparsers(dest='cmd', required=True)
    a1 = sub.add_parser('analyze')
    a1.add_argument('dump')
    a1.add_argument('--stock')
    a2 = sub.add_parser('build')
    a2.add_argument('--dump', required=True)
    a2.add_argument('--stock', required=True)
    g = a2.add_mutually_exclusive_group(required=True)
    g.add_argument('--firmware')
    g.add_argument('--to-stock', action='store_true')
    a2.add_argument('-o', '--out')
    a2.add_argument('--emu', action='store_true', help='rehearse both images on the emulated radio')
    a = ap.parse_args(argv)
    LANG[0] = a.lang
    if a.cmd == 'analyze':
        dump = open(a.dump, 'rb').read()
        sf = None
        ordinary = None
        if a.stock:
            stock, k = load_stock(a.stock)
            sf = stock_flash(stock)
            img, _, checks = to_stock_image(stock, k)
            if all(ok for _, ok, _ in checks) and len(dump) == jc.FLASH_SIZE:
                ordinary = jc.match_image(img, dump)
        rep = jc.analyze(dump, sf)
        if rep['chain']:
            for r in chain_rows(rep['chain']):
                print('%-8s %-14s %8s  hdr %s calc %s %-4s %s' % r)
        for lvl, t in analysis_lines(rep, ordinary):
            print('%-5s %s' % (lvl, t))
        return 0
    dump = open(a.dump, 'rb').read()
    img, name, checks, k, m = prepare(dump, a.stock, None if a.to_stock else a.firmware)
    for c, ok, d in checks:
        print('%-12s %s %s' % (c, 'ok ' if ok else 'BAD', d))
    if m is None:
        print('FAILED: the image does not pass the ordinary checks')
        return 1
    print('ordinary: %s' % m['ordinary']['why'])
    for s, ch in m['tried'][1:]:
        print('tried %-12s %s' % (s, ch['why']))
    if not m['ok']:
        print('FAILED: %s' % m['why'])
        return 1
    print('strategy: %s: %s' % (m['strategy'], strategy_text(m['strategy'])))
    print('SHA-256: %s' % jc.sha256(m['image']))
    if a.emu:
        stock = open(a.stock, 'rb').read()
        for label, im in (('ordinary', img), ('matched', m['image'])):
            ok, msg, ch = rehearse(dump, stock, k, im)
            print('emulated %s: %s | %s' % (label, msg, ch['why']))
    if a.out:
        open(a.out, 'wb').write(m['image'])
        print('wrote %s' % a.out)
    return 0


# -------------------------------------------------------------------------------------------------------- GUI
def gui(after=None):
    """after: called with a dict of the window's actions once it is up (tests and screenshots)."""
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk

    try:
        cfg = json.load(open(SETTINGS, encoding='utf-8'))
    except (OSError, ValueError):
        cfg = {}
    LANG[0] = cfg.get('lang', 'bg')

    root = tk.Tk()
    root.minsize(980, 680)
    ev = queue.Queue()
    st = {'busy': False, 'cancel': threading.Event(), 'listen': None, 'image': None, 'ordinary': None,
          'match': None, 'checks': [], 'kind': None, 'rehearsed': None, 'name': ''}
    logged = []           # (level, text) kept for a language switch
    v = {k: tk.StringVar(value=cfg.get(k, d)) for k, d in (
        ('board', BOARDS[0][0]), ('esp_port', ''), ('jltool', JLTOOL), ('device', ''), ('dump', ''),
        ('stock', ''), ('firmware', ''), ('what', 'file'), ('port', ''), ('baud', '19200'))}
    v_hint = tk.StringVar()
    w = {}

    def save_cfg():
        d = {k: x.get() for k, x in v.items()}
        d['lang'] = LANG[0]
        try:
            json.dump(d, open(SETTINGS, 'w', encoding='utf-8'), indent=1)
        except OSError:
            pass

    # ---- log
    def log(text, level='info'):
        ev.put(('log', level, text))

    def hint(text):
        ev.put(('hint', text))
        ev.put(('log', 'do', text))

    def put_log(level, text):
        logw = w.get('log')
        if logw is None:
            return
        logw.configure(state='normal')
        stamp = time.strftime('%H:%M:%S ')
        pre = {'do': '➜ ', 'ok': '✓ ', 'warn': '! ', 'err': '✗ '}.get(level, '  ')
        logw.insert('end', stamp, 'time')
        logw.insert('end', pre + text + '\n', level)
        logw.see('end')
        logw.configure(state='disabled')

    def pump():
        try:
            while True:
                e = ev.get_nowait()
                if e[0] == 'log':
                    logged.append((e[1], e[2]))
                    put_log(e[1], e[2])
                elif e[0] == 'hint':
                    v_hint.set(e[1])
                elif e[0] == 'progress':
                    w['bar']['value'] = int(e[1] * 1000)
                elif e[0] == 'call':
                    e[1]()
                elif e[0] == 'done':
                    st['busy'] = False
                    set_busy(False)
        except queue.Empty:
            pass
        root.after(60, pump)

    def ui(fn):
        ev.put(('call', fn))

    def run_bg(fn):
        if st['busy']:
            log(L('Изчакай: друга задача още работи.', 'Wait: another task is still running.'), 'warn')
            return
        st['busy'] = True
        st['cancel'].clear()
        set_busy(True)

        def worker():
            try:
                fn()
            except uf.Cancelled:
                log(L('Спряно.', 'Stopped.'), 'warn')
            except Exception as e:  # noqa: BLE001
                log(L('Грешка: %s', 'Error: %s') % e, 'err')
            finally:
                ev.put(('done',))
        threading.Thread(target=worker, daemon=True).start()

    def set_busy(b):
        for k in ('flash_btn',):
            if k in w:
                w[k].configure(state='disabled' if b or not can_flash() else 'normal')
        if 'stop_btn' in w:
            w['stop_btn'].configure(state='normal' if b else 'disabled')

    def run_cmd(args, cwd=None):
        log('$ ' + ' '.join('"%s"' % a if ' ' in a else a for a in args), 'info')
        p = subprocess.Popen(args, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                             errors='replace')
        for line in p.stdout:
            if line.strip():
                log('   ' + line.rstrip(), 'info')
            if st['cancel'].is_set():
                p.terminate()
                raise uf.Cancelled()
        return p.wait()

    def ports():
        try:
            from serial.tools import list_ports
            return ['%s  %s' % (p.device, p.description) for p in list_ports.comports()]
        except Exception:  # noqa: BLE001
            return []

    def browse(var, types, save=False):
        f = (filedialog.asksaveasfilename if save else filedialog.askopenfilename)(filetypes=types)
        if f:
            var.set(f)
            save_cfg()

    # ---- step 1: ESP32
    def board():
        return next((b for b in BOARDS if b[0] == v['board'].get()), BOARDS[0])

    def wiring_text():
        b = board()
        return L(
            'Свързване (кутията отворена, батерията вътре):\n'
            '  пад G  →  GND на ESP32 и черния проводник на USB кабела към компютъра\n'
            '  пад P (D+)  →  %s през резистор 220 Ω - 1 kΩ, и зеления проводник\n'
            '  пад M (D−)  →  %s през резистор 220 Ω - 1 kΩ, и белия проводник\n'
            '  пад V  →  НЕ се свързва (червеният проводник се изолира)\n'
            'Бутон на ESP32: %s.  Лампичка: %s.  Само 3,3 V платка.',
            'Wiring (case open, battery in):\n'
            '  pad G  →  ESP32 GND and the USB cable\'s black wire to the PC\n'
            '  pad P (D+)  →  %s through a 220 Ω - 1 kΩ resistor, and the green wire\n'
            '  pad M (D−)  →  %s through a 220 Ω - 1 kΩ resistor, and the white wire\n'
            '  pad V  →  NOT connected (tape off the red wire)\n'
            'ESP32 button: %s.  LED: %s.  3.3 V boards only.') % (b[2], b[3], b[4], b[5])

    def esp_upload():
        b = board()

        def job():
            hint(L('Свържи ESP32 с компютъра по неговия USB. Качвам програмата...',
                   'Plug the ESP32 into the PC by its own USB. Uploading...'))
            pio = 'pio'
            try:
                rc = run_cmd([pio, 'run', '-e', b[1], '-t', 'upload'], cwd=os.path.join(HERE, 'jl_usbkey'))
            except FileNotFoundError:
                log(L('Няма PlatformIO (pio). Инсталирай го: pip install platformio', 'PlatformIO (pio) is missing. '
                      'Install it: pip install platformio'), 'err')
                return
            if rc == 0:
                log(L('Програмата е в ESP32.', 'The program is in the ESP32.'), 'ok')
                hint(L('Избери порта на ESP32 и натисни "Слушай ESP32".', 'Pick the ESP32\'s port and press '
                       '"Listen to the ESP32".'))
            else:
                log(L('Качването не успя (код %d). Задръж BOOT на ESP32, докато започне качването, и опитай пак.',
                      'Upload failed (code %d). Hold BOOT on the ESP32 until the upload starts, and try again.') % rc,
                    'err')
        run_bg(job)

    def esp_listen():
        if st['listen']:
            st['listen'].set()
            st['listen'] = None
            w['listen_btn'].configure(text=L('Слушай ESP32', 'Listen to the ESP32'))
            return
        port = v['esp_port'].get().split()[0] if v['esp_port'].get() else ''
        if not port:
            log(L('Избери порта на ESP32.', 'Pick the ESP32\'s port.'), 'warn')
            return
        save_cfg()
        stop = threading.Event()
        st['listen'] = stop
        w['listen_btn'].configure(text=L('Спри слушането', 'Stop listening'))

        def listen():
            try:
                import serial
                s = serial.serial_for_url(port, 115200, timeout=0.2)
            except Exception as e:  # noqa: BLE001
                log(L('Портът не се отваря: %s', 'Cannot open the port: %s') % e, 'err')
                return
            hint(L('Радиото изключено. Натисни бутона на ESP32 и до 5 секунди включи радиото. Екранът остава тъмен.',
                   'Radio off. Press the ESP32\'s button and switch the radio on within 5 seconds. The screen stays '
                   'dark.'))
            buf = b''
            while not stop.is_set():
                buf += s.read(256)
                while b'\n' in buf:
                    line, buf = buf.split(b'\n', 1)
                    t = line.decode('latin1').strip()
                    if not t:
                        continue
                    log('ESP32: ' + t)
                    if 'D+ went high' in t:
                        hint(L('ESP32 видя отговор. Търся диска BR23 UBOOT1.00 на компютъра...',
                               'The ESP32 saw an answer. Looking for the BR23 UBOOT1.00 disk on the PC...'))
                        time.sleep(2)
                        ui(find_disk)
                    elif 'No answer' in t:
                        hint(L('Няма отговор. Изключи радиото, провери проводниците P и M и опитай пак.',
                               'No answer. Switch the radio off, check the P and M wires and try again.'))
                    elif 'already high' in t:
                        hint(L('D+ вече е високо: първо изключи радиото.', 'D+ is already high: switch the radio '
                               'off first.'))
            s.close()
        threading.Thread(target=listen, daemon=True).start()

    # ---- step 2: dump
    def check_admin():
        if is_admin():
            log(L('Програмата работи като администратор.', 'Running as administrator.'), 'ok')
        else:
            log(L('Не е администратор. jl-uboot-tool чете диска само като администратор: затвори и пусни отново с '
                  '"Run as administrator".', 'Not an administrator. jl-uboot-tool reads the disk only as administrator: '
                  'close and start again with "Run as administrator".'), 'warn')

    def find_disk():
        found = find_br23()
        if not found:
            log(L('Не намирам диск BR23 / UBOOT. Ако Windows показва "Unknown USB Device", радиото е тръгнало '
                  'нормално: изключи го и опитай пак със стъпка 1.', 'No BR23 / UBOOT disk. If Windows shows '
                  '"Unknown USB Device", the radio started normally: switch it off and try step 1 again.'), 'warn')
            return
        for d, m in found:
            log(L('Намерен: %s  (%s)', 'Found: %s  (%s)') % (d, m), 'ok')
        v['device'].set(found[0][0])
        save_cfg()
        if len(found) > 1:
            log(L('Има повече от един: провери кой е радиото.', 'More than one: check which is the radio.'), 'warn')
        hint(L('Натисни "Прочети 2 пъти". Около минута; не пипай радиото.', 'Press "Read twice". About a minute; '
               'don\'t touch the radio.'))

    def read_dump():
        dev, tool = v['device'].get().strip(), v['jltool'].get().strip()
        if not dev:
            log(L('Първо намери диска (BR23).', 'Find the disk (BR23) first.'), 'warn')
            return
        if not os.path.exists(tool):
            log(L('Няма jl-uboot-tool на %s. Клонирай https://github.com/kagaimiq/jl-uboot-tool до това '
                  'хранилище или посочи пътя.', 'No jl-uboot-tool at %s. Clone https://github.com/kagaimiq/'
                  'jl-uboot-tool next to this repository or set the path.') % tool, 'err')
            return
        if not is_admin():
            check_admin()
        save_cfg()

        def job():
            os.makedirs(BACKUPS, exist_ok=True)
            stamp = datetime.datetime.now().strftime('%Y%m%d-%H%M')
            fa = os.path.join(BACKUPS, 'internal-%s-a.bin' % stamp)
            fb = os.path.join(BACKUPS, 'internal-%s-b.bin' % stamp)
            hint(L('Чета вътрешната памет два пъти...', 'Reading the internal flash twice...'))
            rc = run_cmd([sys.executable, tool, '--device', dev, 'read 0 0x100000 %s' % fa,
                          'read 0 0x100000 %s' % fb], cwd=os.path.dirname(tool))
            if rc != 0 or not (os.path.exists(fa) and os.path.exists(fb)):
                log(L('Четенето не успя (код %s). Изключи радиото и започни от стъпка 1 отначало.',
                      'The read failed (code %s). Switch the radio off and start again from step 1.') % rc, 'err')
                return
            a, b = open(fa, 'rb').read(), open(fb, 'rb').read()
            log('A: %d B, SHA-256 %s' % (len(a), jc.sha256(a)))
            log('B: %d B, SHA-256 %s' % (len(b), jc.sha256(b)))
            if a != b or len(a) != jc.FLASH_SIZE:
                log(L('Двете четения се различават или не са 1 MB: връзката е прекъсвала. Прочети пак (без USB хъб).',
                      'The two reads differ or are not 1 MB: the link dropped. Read again (no USB hub).'), 'err')
                return
            log(L('Двете четения са еднакви. Dump: %s', 'Both reads are identical. Dump: %s') % fa, 'ok')
            ui(lambda: v['dump'].set(fa))
            ui(save_cfg)
            hint(L('Копирай файла и на друго място (флашка). Изключи и включи радиото: тръгва нормално. После '
                   'стъпка 3: Анализ.', 'Copy the file somewhere else too (a USB stick). Switch the radio off and '
                   'on: it starts normally. Then step 3: Analysis.'))
        run_bg(job)

    # ---- step 3: analysis
    def get_dump():
        p = v['dump'].get().strip()
        if not p:
            raise ValueError(L('Избери dump файл (1 MB).', 'Pick a dump file (1 MB).'))
        return open(p, 'rb').read()

    def analyze_now():
        save_cfg()

        def job():
            dump = get_dump()
            log(L('Анализ на %s (%d байта, SHA-256 %s)', 'Analysing %s (%d bytes, SHA-256 %s)')
                % (os.path.basename(v['dump'].get()), len(dump), jc.sha256(dump)[:16]))
            sf = ordinary = None
            if v['stock'].get().strip():
                stock, k = load_stock(v['stock'].get().strip())
                log(L('Стоков файл: %s %s', 'Stock file: %s %s') % (uf.KINDS[k]['label'], uf.KINDS[k]['stockName']))
                sf = stock_flash(stock)
                img, _, checks = to_stock_image(stock, k)
                if all(ok for _, ok, _ in checks) and len(dump) == jc.FLASH_SIZE:
                    ordinary = jc.match_image(img, dump)
            else:
                log(L('Без стоков файл: сравнението със стоковия и пробата на обикновено флашване се пропускат.',
                      'No stock file: the comparison with stock and the ordinary-flash trial are skipped.'), 'warn')
            rep = jc.analyze(dump, sf)
            rows = chain_rows(rep['chain']) if rep['chain'] else []
            ui(lambda: fill_tree(w['chain'], rows))
            for lvl, t in analysis_lines(rep, ordinary):
                log(t, lvl)
            if rep['size_ok']:
                hint(L('Стъпка 4: избери фърмуера и натисни "Подготви".', 'Step 4: pick the firmware and press '
                       '"Prepare".'))
        run_bg(job)

    def fill_tree(tree, rows):
        tree.delete(*tree.get_children())
        for r in rows:
            tree.insert('', 'end', values=r, tags=(r[-1] if r[-1] in ('ok',) else 'bad',))

    # ---- step 4: build
    def prepare_now():
        save_cfg()
        st['image'] = st['match'] = st['rehearsed'] = None
        refresh_flash_btn()

        def job():
            dump = get_dump()
            if not v['stock'].get().strip():
                raise ValueError(L('Избери стоковия .ufw файл на радиото.', 'Pick the radio\'s stock .ufw.'))
            fw = v['firmware'].get().strip() if v['what'].get() == 'file' else None
            if v['what'].get() == 'file' and not fw:
                raise ValueError(L('Избери файл с фърмуер (.ufw или .json).', 'Pick a firmware file (.ufw or .json).'))
            img, name, checks, k, m = prepare(dump, v['stock'].get().strip(), fw)
            rows = [(c, 'ok' if ok else L('ЛОШО', 'BAD'), d) for c, ok, d in checks]
            ui(lambda: fill_checks(rows))
            if m is None:
                log(L('Файлът не минава обикновените проверки: не се флашва.', 'The file fails the ordinary checks: '
                      'not flashed.'), 'err')
                return
            o = m['ordinary']
            if o['ok']:
                log(L('Обикновеното флашване минава проверката на loader-а за това радио.', 'The ordinary flash passes '
                      'the loader\'s check on this radio.'), 'ok')
            else:
                log(L('Обикновено флашване: 0x%02X, %s', 'Ordinary flash: 0x%02X, %s') % (o['code'] or 0, o['why']),
                    'warn')
            for s, ch in m['tried'][1:]:
                log(L('  опит %s: %s', '  tried %s: %s') % (s, ch['why']), 'ok' if ch['ok'] else 'info')
            if not m['ok']:
                log(L('Няма поправка, която да минава: %s. Не флашвай.', 'No fix passes: %s. Don\'t flash.') % m['why'],
                    'err')
                return
            st.update(image=m['image'], ordinary=img, match=m, checks=checks, kind=k, name=name)
            log(L('Избрано: %s. %s', 'Chosen: %s. %s') % (m['strategy'], strategy_text(m['strategy'])), 'ok')
            log('SHA-256: %s' % jc.sha256(m['image']))
            if k.startswith('nrfb'):
                log(L('Само за радио, което е дошло със стоков %s (MENU > Radio Info, преди първото флашване).',
                      'Only for a radio that shipped with stock %s (MENU > Radio Info, before the first flash).')
                    % uf.KINDS[k]['stockName'], 'warn')
            ui(refresh_flash_btn)
            hint(L('Стъпка 5: репетиция на емулатора с твоя dump.', 'Step 5: rehearsal on the emulator with your dump.'))
        run_bg(job)

    def fill_checks(rows):
        t = w['checks']
        t.delete(*t.get_children())
        for c, ok, d in rows:
            t.insert('', 'end', values=(c, ok, d))

    def save_image():
        if not st['image']:
            log(L('Първо "Подготви".', 'Press "Prepare" first.'), 'warn')
            return
        f = filedialog.asksaveasfilename(defaultextension='.ufw', filetypes=[('UFW', '*.ufw')],
                                         initialfile='matched-%s.ufw' % jc.sha256(st['image'])[:8])
        if f:
            open(f, 'wb').write(st['image'])
            log(L('Записан: %s', 'Saved: %s') % f, 'ok')

    # ---- step 5: rehearsal
    def rehearse_now():
        if not st['image']:
            log(L('Първо стъпка 4: "Подготви".', 'Step 4 first: "Prepare".'), 'warn')
            return

        def job():
            dump = get_dump()
            stock = open(v['stock'].get().strip(), 'rb').read()
            k = st['kind']
            steps = [] if st['match']['strategy'] == 'none' else [('ordinary', st['ordinary'])]
            steps.append(('matched', st['image']))
            passed = False
            for label, im in steps:
                txt = {'ordinary': L('обикновения файл', 'the ordinary file'),
                       'matched': L('подготвения файл', 'the prepared file')}[label]
                log(L('Емулирано радио от твоя dump, флашвам %s...', 'Emulated radio from your dump, flashing %s...')
                    % txt)
                ev.put(('progress', 0))
                radio = uf.EmuRadio(stock, k, flash=dump, loader_check=True)
                radio.keys_update = True
                radio.log = lambda s: log('   ' + s)
                ok, msg = uf.flash_radio(uf.EmuLink(radio), im, lambda s: log('   ' + s),
                                         lambda p: ev.put(('progress', p)), st['cancel'])
                time.sleep(0.2)
                ch = jc.verify_chain(radio.flash)
                bok, app, bad = radio.boot_check()
                log('   %s' % msg, 'ok' if ok else 'warn')
                if label == 'matched':
                    passed = ok and ch['ok'] and bok
                    log(L('Подготвеният файл: %s', 'The prepared file: %s') %
                        (L('мина (0x00), проверката на loader-а и началната проверка са наред',
                           'passed (0x00), the loader\'s check and the boot check are fine') if passed else
                         L('НЕ мина: %s', 'did NOT pass: %s') % ch['why']), 'ok' if passed else 'err')
                else:
                    log(L('Обикновеният файл: %s (очаквано, ако радиото е засегнато)', 'The ordinary file: %s '
                          '(expected if the radio is affected)') % ('0x00' if ok else ch['why']),
                        'info' if not ok else 'warn')
            st['rehearsed'] = jc.sha256(st['image']) if passed else None
            ui(refresh_flash_btn)
            if passed:
                hint(L('Стъпка 6: зареди батерията, свържи кабела K1 и включи радиото в режим за обновяване.',
                       'Step 6: charge the battery, plug in the K1 cable and put the radio in update mode.'))
        run_bg(job)

    # ---- step 6: flash
    def can_flash():
        return bool(st['image']) and st['rehearsed'] == jc.sha256(st['image'])

    def refresh_flash_btn():
        if 'flash_btn' in w:
            w['flash_btn'].configure(state='normal' if can_flash() and not st['busy'] else 'disabled')

    def flash_now():
        if not can_flash():
            log(L('Флашването се отключва след успешна репетиция на същия файл.', 'Flashing unlocks after a passed '
                  'rehearsal of the same file.'), 'warn')
            return
        port = v['port'].get().split()[0] if v['port'].get() else ''
        if not port:
            log(L('Избери порта на кабела K1.', 'Pick the K1 cable\'s port.'), 'warn')
            return
        save_cfg()
        if uf.needs_rescue_warning(st['checks']) and not messagebox.askyesno(
                L('Не се възстановява по кабел', 'Not recoverable over the cable'),
                uf.RESCUE_WARNING + L('\n\nПродължаваш ли?', '\n\nContinue anyway?'), icon='warning', default='no'):
            return
        if not messagebox.askyesno(L('Флашване на истинско радио', 'Flash a real radio'), L(
                'Флашвам "%s" (%s) на радиото на %s?\n\nТова не е пробвано на радио. Само за радиото, от което е '
                'dump-ът. Батерията заредена. Режим за обновяване: изключи, задръж PTT-A и =, включи, пусни при '
                'UPDATE..., после натисни Да. Не вади кабела, докато радиото не се рестартира.',
                'Flash "%s" (%s) to the radio on %s?\n\nThis has not been tried on a radio. Only for the radio the '
                'dump came from. Battery charged. Update mode: switch off, hold PTT-A and =, switch on, let go at '
                'UPDATE..., then press Yes. Keep the cable in until the radio restarts.')
                % (st['name'], st['match']['strategy'], port), icon='warning', default='no'):
            return
        uf.LOADER_BAUD = int(v['baud'].get())
        try:
            link = uf.SerialLink(port)
        except Exception as e:  # noqa: BLE001
            log(L('Портът не се отваря: %s', 'Cannot open the port: %s') % e, 'err')
            return
        img = st['image']

        def job():
            trace, path = uf.open_trace()
            if path:
                log(L('Байтов лог: %s', 'Byte log: %s') % path)
            hint(L('Флашвам. Не изключвай радиото и не вади кабела.', 'Flashing. Don\'t switch the radio off or pull '
                   'the cable.'))
            try:
                ok, msg = uf.flash_radio(link, img, log, lambda p: ev.put(('progress', p)), st['cancel'], trace)
            finally:
                link.close()
                if trace:
                    trace.close()
            log(msg, 'ok' if ok else 'err')
            if ok:
                hint(L('Готово: loader-ът отговори 0x00. Радиото се рестартира. Пази dump-а.',
                       'Done: the loader answered 0x00. The radio restarts. Keep the dump.'))
            elif '0x88' in msg:
                hint(L('0x88: не изключвай кабела. Радиото чака в loader-а. Запази байтовия лог и пиши, преди да '
                       'опитваш друго.', '0x88: keep the cable in. The radio waits in its loader. Save the byte log '
                       'and ask before trying anything else.'))
            else:
                hint(L('Прочети съобщението по-горе: то казва какво да направиш.', 'Read the message above: it says '
                       'what to do.'))
        run_bg(job)

    # ---- layout
    def build():
        for c in root.winfo_children():
            c.destroy()
        w.clear()
        root.title(L('UV-5R Mini: dump и флашване без 0x88', 'UV-5R Mini: dump and flash without 0x88'))
        top = ttk.Frame(root, padding=(10, 8, 10, 0))
        top.pack(fill='x')
        ttk.Label(top, text=L('Безопасно флашване от dump', 'Flash from a dump'),
                  font=('TkDefaultFont', 13, 'bold')).pack(side='left')
        lang = ttk.Frame(top)
        lang.pack(side='right')
        for code, label in (('bg', 'Български'), ('en', 'English')):
            ttk.Button(lang, text=label, command=lambda c=code: switch(c),
                       state='disabled' if LANG[0] == code else 'normal').pack(side='left', padx=2)

        hintbar = tk.Label(root, textvariable=v_hint, anchor='w', justify='left', bg='#fff4d6', fg='#5a3d00',
                           font=('TkDefaultFont', 11, 'bold'), padx=10, pady=6, wraplength=940)
        hintbar.pack(fill='x', padx=10, pady=6)

        pw = ttk.PanedWindow(root, orient='vertical')
        pw.pack(fill='both', expand=True, padx=10)
        nb = ttk.Notebook(pw)
        pw.add(nb, weight=3)

        def tab(title):
            f = ttk.Frame(nb, padding=10)
            f.columnconfigure(1, weight=1)
            nb.add(f, text=title)
            return f

        def row_file(f, r, label, var, types, extra=None):
            ttk.Label(f, text=label).grid(row=r, column=0, sticky='w', pady=3)
            ttk.Entry(f, textvariable=var).grid(row=r, column=1, sticky='ew', padx=6)
            ttk.Button(f, text=L('Избери...', 'Browse...'), command=lambda: browse(var, types)).grid(row=r, column=2)
            if extra:
                extra(f, r)

        def btns(f, r, items):
            b = ttk.Frame(f)
            b.grid(row=r, column=0, columnspan=3, sticky='w', pady=6)
            for key, text, cmd in items:
                x = ttk.Button(b, text=text, command=cmd)
                x.pack(side='left', padx=(0, 6))
                if key:
                    w[key] = x
            return b

        # 1 ESP32
        f = tab(L('1. ESP32', '1. ESP32'))
        ttk.Label(f, text=L('Платка', 'Board')).grid(row=0, column=0, sticky='w')
        cb = ttk.Combobox(f, textvariable=v['board'], values=[b[0] for b in BOARDS], state='readonly')
        cb.grid(row=0, column=1, sticky='w', padx=6)
        wl = ttk.Label(f, text=wiring_text(), justify='left', font=('TkFixedFont', 10))
        wl.grid(row=1, column=0, columnspan=3, sticky='w', pady=6)
        cb.bind('<<ComboboxSelected>>', lambda e: (wl.configure(text=wiring_text()), save_cfg()))
        btns(f, 2, [(None, L('Качи програмата в ESP32 (PlatformIO)', 'Upload the program to the ESP32 (PlatformIO)'),
                     esp_upload)])
        ttk.Label(f, text=L('Порт на ESP32', 'ESP32 port')).grid(row=3, column=0, sticky='w')
        pc = ttk.Combobox(f, textvariable=v['esp_port'], values=ports())
        pc.grid(row=3, column=1, sticky='ew', padx=6)
        ttk.Button(f, text=L('Обнови', 'Refresh'), command=lambda: pc.configure(values=ports())).grid(row=3, column=2)
        btns(f, 4, [('listen_btn', L('Слушай ESP32', 'Listen to the ESP32'), esp_listen)])

        # 2 dump
        f = tab(L('2. Dump', '2. Dump'))
        row_file(f, 0, 'jl-uboot-tool', v['jltool'], [('Python', '*.py')])
        ttk.Label(f, text=L('Диск на радиото', 'Radio disk')).grid(row=1, column=0, sticky='w', pady=3)
        ttk.Entry(f, textvariable=v['device']).grid(row=1, column=1, sticky='ew', padx=6)
        btns(f, 2, [(None, L('Провери администратор', 'Check administrator'), check_admin),
                    (None, L('Намери диска BR23', 'Find the BR23 disk'), find_disk),
                    (None, L('Прочети 2 пъти', 'Read twice'), read_dump)])
        ttk.Label(f, text=L('Файловете отиват в %s. Външната памет (канали, калибровка) се чете с '
                            'tools/jl_extflash (нужен е pi32v2 компилатор); пази и CHIRP копие.',
                            'Files go to %s. The external flash (channels, calibration) is read with tools/jl_extflash '
                            '(needs the pi32v2 compiler); keep a CHIRP copy too.') % BACKUPS,
                  wraplength=900, foreground='#555').grid(row=3, column=0, columnspan=3, sticky='w')

        # 3 analysis
        f = tab(L('3. Анализ', '3. Analysis'))
        row_file(f, 0, L('Dump (1 MB)', 'Dump (1 MB)'), v['dump'], [('BIN', '*.bin'), ('*', '*.*')])
        row_file(f, 1, L('Стоков .ufw', 'Stock .ufw'), v['stock'], [('UFW', '*.ufw')])
        btns(f, 2, [(None, L('Анализирай', 'Analyse'), analyze_now)])
        cols = ('addr', 'name', 'len', 'crc', 'calc', 'last', 'state')
        t = ttk.Treeview(f, columns=cols, show='headings', height=6)
        for c, h, wd in zip(cols, (L('Адрес', 'Address'), L('Област', 'Area'), L('Дължина', 'Length'),
                                   L('CRC в заглавието', 'Header CRC'), L('CRC в паметта', 'Flash CRC'),
                                   L('Последна', 'Last'), L('Проверка', 'Check')), (90, 150, 90, 120, 120, 80, 80)):
            t.heading(c, text=h)
            t.column(c, width=wd, anchor='w')
        t.tag_configure('bad', foreground='#b00020')
        t.grid(row=3, column=0, columnspan=3, sticky='nsew')
        f.rowconfigure(3, weight=1)
        w['chain'] = t

        # 4 build
        f = tab(L('4. Изграждане', '4. Build'))
        row_file(f, 0, L('Dump (1 MB)', 'Dump (1 MB)'), v['dump'], [('BIN', '*.bin'), ('*', '*.*')])
        row_file(f, 1, L('Стоков .ufw', 'Stock .ufw'), v['stock'], [('UFW', '*.ufw')])
        what = ttk.Frame(f)
        what.grid(row=2, column=0, columnspan=3, sticky='ew', pady=3)
        ttk.Radiobutton(what, text=L('Фърмуер от файл:', 'Firmware from file:'), variable=v['what'],
                        value='file').pack(side='left')
        ttk.Entry(what, textvariable=v['firmware']).pack(side='left', fill='x', expand=True, padx=6)
        ttk.Button(what, text=L('Избери...', 'Browse...'),
                   command=lambda: (browse(v['firmware'], [('UFW / patch', '*.ufw *.json')]),
                                    v['what'].set('file'))).pack(side='left')
        ttk.Radiobutton(what, text=L('Стоковия обратно', 'Stock back'), variable=v['what'],
                        value='stock').pack(side='left', padx=8)
        btns(f, 3, [(None, L('Подготви', 'Prepare'), prepare_now),
                    (None, L('Запази .ufw...', 'Save .ufw...'), save_image)])
        t = ttk.Treeview(f, columns=('c', 'ok', 'd'), show='headings', height=6)
        for c, h, wd in (('c', L('Проверка', 'Check'), 120), ('ok', '', 60), ('d', L('Подробно', 'Detail'), 640)):
            t.heading(c, text=h)
            t.column(c, width=wd, anchor='w')
        t.grid(row=4, column=0, columnspan=3, sticky='nsew')
        f.rowconfigure(4, weight=1)
        w['checks'] = t

        # 5 rehearsal
        f = tab(L('5. Репетиция', '5. Rehearsal'))
        ttk.Label(f, text=L('Вграденото емулирано радио започва с твоя dump в паметта и след записа проверява '
                            'областите като loader-а. Обикновеният файл трябва да даде същото, което би дал на '
                            'радиото; подготвеният трябва да мине с 0x00. Емулира протокола и паметта, не процесора.',
                            'The built-in emulated radio starts with your dump in its flash and after the write checks '
                            'the areas as the loader does. The ordinary file should do what it would on the radio; the '
                            'prepared one must pass with 0x00. It emulates the protocol and the flash, not the CPU.'),
                  wraplength=900, justify='left').grid(row=0, column=0, columnspan=3, sticky='w')
        btns(f, 1, [(None, L('Пусни репетицията', 'Run the rehearsal'), rehearse_now)])

        # 6 flash
        f = tab(L('6. Флашване', '6. Flash'))
        ttk.Label(f, text=L('Порт на кабела K1', 'K1 cable port')).grid(row=0, column=0, sticky='w')
        pc2 = ttk.Combobox(f, textvariable=v['port'], values=ports())
        pc2.grid(row=0, column=1, sticky='ew', padx=6)
        ttk.Button(f, text=L('Обнови', 'Refresh'), command=lambda: pc2.configure(values=ports())).grid(row=0, column=2)
        ttk.Label(f, text=L('Скорост на loader-а', 'Loader speed')).grid(row=1, column=0, sticky='w', pady=3)
        ttk.Combobox(f, textvariable=v['baud'], values=('9600', '19200', '38400'), width=8,
                     state='readonly').grid(row=1, column=1, sticky='w', padx=6)
        ttk.Label(f, text=L('Бутонът се отключва след успешна репетиция. Не е пробвано на радио: флашваш на своя '
                            'отговорност.', 'The button unlocks after a passed rehearsal. Not tried on a radio: you '
                            'flash at your own risk.'), foreground='#8a5a00', wraplength=900).grid(
            row=2, column=0, columnspan=3, sticky='w', pady=4)
        btns(f, 3, [('flash_btn', L('Флашни', 'Flash'), flash_now)])
        w['notebook'] = nb

        # log
        lf = ttk.Frame(pw)
        pw.add(lf, weight=2)
        bar = ttk.Progressbar(lf, maximum=1000)
        bar.pack(fill='x', pady=(6, 4))
        w['bar'] = bar
        logw = tk.Text(lf, height=12, wrap='word', state='disabled', font=('TkFixedFont', 10), bg='#1e1e1e',
                       fg='#d4d4d4', insertbackground='#d4d4d4')
        sb = ttk.Scrollbar(lf, command=logw.yview)
        logw.configure(yscrollcommand=sb.set)
        sb.pack(side='right', fill='y')
        logw.pack(fill='both', expand=True)
        for tag, color in (('ok', '#7ccf7c'), ('warn', '#e6b450'), ('err', '#ff6b6b'), ('do', '#6cb6ff'),
                           ('time', '#808080')):
            logw.tag_configure(tag, foreground=color)
        logw.tag_configure('do', font=('TkFixedFont', 10, 'bold'))
        w['log'] = logw
        bottom = ttk.Frame(root, padding=(10, 4, 10, 8))
        bottom.pack(fill='x')
        w['stop_btn'] = ttk.Button(bottom, text=L('Спри', 'Stop'), command=st['cancel'].set, state='disabled')
        w['stop_btn'].pack(side='right')
        ttk.Button(bottom, text=L('Запази лога...', 'Save the log...'), command=save_log).pack(side='right', padx=6)
        for lvl, text in logged:
            put_log(lvl, text)
        refresh_flash_btn()

    def save_log():
        f = filedialog.asksaveasfilename(defaultextension='.txt', filetypes=[('Text', '*.txt')])
        if f:
            open(f, 'w', encoding='utf-8').write('\n'.join('%s %s' % x for x in logged))

    def switch(code):
        LANG[0] = code
        save_cfg()
        h = v_hint.get()
        build()
        v_hint.set(h)

    build()
    v_hint.set(L('Започни от стъпка 1: подготви ESP32. Имаш ли вече dump, отиди на стъпка 3.',
                 'Start at step 1: prepare the ESP32. If you already have a dump, go to step 3.'))
    log(L('Нищо от това не е пробвано на радио. Не изтрива и не пише нищо, преди стъпка 6.',
          'None of this has been tried on a radio. Nothing is erased or written before step 6.'), 'warn')
    if os.name == 'nt' and not is_admin():
        log(L('Не е администратор: стъпка 2 (dump) ще иска администратор.', 'Not an administrator: step 2 (dump) '
              'will need one.'), 'warn')
    root.after(60, pump)
    if after:
        api = {'root': root, 'v': v, 'w': w, 'st': st, 'analyze': analyze_now, 'prepare': prepare_now,
               'rehearse': rehearse_now, 'switch': switch, 'log': log, 'hint': hint}
        root.after(300, lambda: after(api))
    root.mainloop()


def main():
    if len(sys.argv) > 1:
        sys.exit(cli(sys.argv[1:]))
    gui()


if __name__ == '__main__':
    main()
