# Launchers and widgets

Launchers are built. The first one, SIMPLE HOME, has been tried on one radio by one person (squelch, key lock, theme colors and the short menu; typing a frequency in VFO mode was not yet). Widgets are a design only.

Apps should be able to change the home screen, as on a phone:

- A **launcher** replaces the home screen.
- A **widget** adds something to the normal home screen.

The system gets a small amount of new code once. After that each launcher or widget is only an app.

## Launchers

### What the user sees

- An app that can be a home screen asks `SET AS HOME?` when it is opened and is not the home app.
- MENU, SYSTEM, `HOME APP` lists `NORMAL` and every installed app that can be a home screen.
- With a home app set, it opens at power-on. Closing another app returns to it.
- Removing the home app gives back the normal home screen.

### What the system does

| Case | Behavior |
| --- | --- |
| Power-on | Open the home app after start-up is complete (after the update mode check) |
| The home app returns `APPS_EXIT` | Open the radio menu. Leaving the menu goes back to the home app. Whether it ever returns it is the app's choice |
| Another app closes | Open the home app again |
| The home app is gone, does not load, or needs a newer system | Show the normal home screen |
| `EXIT` held at power-on | Show the normal home screen for this run |

`EXIT` at power-on already starts the radio with the default colors (`THEME_Init`), so one key covers both ways back.

A launcher that never returns `APPS_EXIT` (to keep a lent radio to a short list) is left by holding `EXIT` at
power-on. That guards against accidents, not against someone who knows the key. The web page and CHIRP can change
settings as before.

`SYS_Feature(SYS_FEATURE_MENU, 1)` (`app/menu.h`) gives an app the menu's settings and the main screen's scan, so a
launcher can have its own short menu. REGION, TX LOCK and HOME APP are refused to apps.

SIMPLE HOME, in the apps repository, is the first launcher.

The system asks the `SET AS HOME?` question, not the app. An app cannot make itself the home app.

### What the menu feature gives an app

`SYS_FEATURE_MENU` (`app/menu.h`, revision 1):

| Member | What it does |
| --- | --- |
| `sections`, `row`, `get`, `option`, `put` | the web page's settings, listed by name and written the same way. REGION, TX LOCK and HOME APP are refused |
| `scan`, `scanning` | the main screen's scan on the selected side: 1 up, -1 down, 0 stop; 0, 1 or 2 (stopped on a signal) |
| `is_home` | the open app is the home app |
| `keylock` | the key lock, as `*` held does it (the padlock shows in the top bar) |
| `open` | the radio's own menu at a section (by name) and a row: any app: it returns `APPS_EXIT` after calling it, the menu opens there, and for a home app leaving the menu comes back to it. REGION, TX LOCK and HOME APP are refused |
| `monitor` | the squelch open while the key just pressed stays down. SIMPLE HOME uses it for `=`, with no hold time |
| `dtmf` | revision 2: the DTMF heard on receive, as the main screen's bottom line shows it, `""` after the hang time. LOCKEE shows a PTT-ID heard with it |

### What the app does

A launcher is an ordinary app with one new declaration, for example `#define APP_HOME 1`. It draws the screen and
handles the keys. For PTT it uses `USER_APP_FULL` with `ptt_stays`, as the signal meter does.

A launcher has only what it is built with. Dual watch, the A and B view and the key shortcuts of the normal home screen do
not come with it. SIMPLE HOME types a frequency itself in VFO mode (`APP_TuneFreq`): the MHz, `*` for the point, then the
decimals, set at eight digits, on MENU or after a pause.

A launcher is unloaded while another app is open and starts again afterward. What it wants to keep, it saves with the
storage feature.

## Widgets

The first version is one widget that puts one line of text on the home screen.

| Item | Proposal |
| --- | --- |
| Where | The bottom line. The system's own messages (transmit time, receive time, warnings) come first |
| How | The widget gives the system a text and a color, as `APP_ModeSay` does for modes. It does not draw |
| Runs | While the normal home screen is shown, from the run slot |
| Stops | While an app is open. It starts again afterward |
| Choosing | MENU, SYSTEM, `WIDGET`: `NONE` or an installed widget |

Examples: call sign, time since power-on, the channel's zone, battery voltage.

Text only keeps a widget from drawing over the radio's screen. A widget with its own area and drawing can come later,
for instance in single VFO mode, which has more room.

The run slot is used so that a widget does not take the background slot, which modes and BITCHAT need.

## Order of work

1. `HOME APP`: the setting, the question, the ways back, and one launcher that shows the channel name large. It covers
   what [pull request 92](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/pull/92) asks for.
2. `WIDGET`: the one-line widget and one example.

## To settle before building

| Question | Notes |
| --- | --- |
| Where the app says it is a launcher or widget | The module header's `flags` byte is full and `zero` holds the shortcut count |
| Where the choice is saved | The 30 spare settings bytes look to be in use. A record on the external flash, like the theme's, would work |
| How often to ask `SET AS HOME?` | Proposal: once per app. `HOME APP` changes it later |
| Calls and dual watch over a launcher | Proposal: the launcher chooses, with `USER_APP` or `USER_APP_RX` as apps do now |
| RAM | The system's RAM is full, so the new state needs something else moved |
| Size | Not measured |
| A widget in the run slot | Not checked: what else uses the slot while the home screen is shown |
