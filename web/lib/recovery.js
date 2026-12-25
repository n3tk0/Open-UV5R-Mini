// Same checks and in-memory transformation as tools/uv5r_flasher.py nrfb05_recovery.
// Keep the original .ufw untouched. Never expose the recovery image as a normal download.
import { KINDS, sha256, applyPatch, ufwFiles, ufwcheck, areaReport, appAreaCrypt, mkufw,
         checkImage, needsRescueWarning, APP_AREA } from './ufw.js';

const REFERENCE = '6d5e478d4aa6ff80324d766289d5f9ba4e1377404cfc8665abf13d5f1fad0322';
const MARKER = 'OPENUV5R-UPDATE-MODE/1 writes=';

export async function makeRecovery(stock, patch, image) {
  if (await sha256(stock) !== KINDS.nrfb05.stockSha) throw Error('Original NRFB V0.05 stock file required.');
  const ref = await applyPatch(patch, stock);
  if (await sha256(ref) !== REFERENCE) throw Error('Expected the NRFB V0.05 1.1.2 loader patch.');
  const checks = await checkImage(image, stock, 'nrfb05');
  if (!checks.every(c => c[1]) || !needsRescueWarning(checks) || !ufwcheck(image).ok)
    throw Error('Choose a checked Open NRFB V0.05 build.');
  const {off, len} = ufwFiles(ref).files['flash.bin'];
  const [ok, app] = areaReport(image.subarray(off, off + len));
  const decoded = ok && new TextDecoder('latin1').decode(app);
  if (!ok || decoded.split(MARKER).length !== 2 || !decoded.includes(MARKER + 'A000-7B000,F9000-FD000;'))
    throw Error('Expected one Open NRFB cable update mode.');
  const normal = mkufw(ref, app);
  if (normal.length !== image.length || normal.some((b,i) => b !== image[i]))
    throw Error('Only an unmodified Open NRFB V0.05 image can be used.');
  const pos = off + APP_AREA;
  const header = appAreaCrypt(ref.slice(pos, pos + 32), 0);
  if (pos !== 0x3200 || header[14] || header[15] ||
      new TextDecoder().decode(header.slice(16, 30)) !== 'app_area_head\0')
    throw Error('Unexpected NRFB V0.05 directory.');
  const base = ref.slice();
  header[14] = 1;
  base.set(appAreaCrypt(header, 0), pos);
  const rec = mkufw(base, app);
  const allowed = new Set([0,1,2,3,68,69,pos,pos+1,pos+14]);
  if (rec.length !== image.length || image[pos+14] === rec[pos+14] || !ufwcheck(rec, app).ok ||
      rec.some((b,i) => b !== image[i] && !allowed.has(i))) throw Error('Recovery image verification failed.');
  return rec;
}
