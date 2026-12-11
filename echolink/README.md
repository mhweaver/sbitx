# EchoLink mode ("Santa on the Air")

`./sbitx --echolink` turns the sBitx into the front end of an EchoLink station. The hand
mic, speaker, volume knob, waterfall and S-meter work as on HF, but the audio goes to and
from EchoLink over the internet and **the radio never transmits**.

```
EchoLink Web (Chromium) --plays--> hw:2,0 ==loopback==> sbitx: shifted up to the 24 kHz IF as USB,
                                                        band noise added, then the normal
                                                        receiver (waterfall, S-meter, speaker)

hand mic --> codec --> sbitx --plays--> hw:1,0 ==loopback==> hw:1,1 --> EchoLink Web microphone
                         |               (silence unless the PTT is held)
                         +--> udp 127.0.0.1:47800 "PTT 1/0" --> ptt_bridge.py --> EchoLink transmit
```

## RF safety

In this mode the function that switches the radio to transmit (`tr_switch()` in
`src/sbitx.c`) returns before it touches anything. On top of that, the two lines that
raise `TX_LINE` (BCM 23) and the external PTT (BCM 12) are skipped, and the codec channel
that feeds the transmitter is zeroed in every audio block. This covers every way of
keying: hand mic, on-screen TX, TUNE, CW key, FT8, macros, hamlib and the web UI.

The mode is chosen on the command line and cannot change while sbitx runs. Settings are
not saved in this mode, so the radio's normal settings are untouched.

For the event, also leave a dummy load (or the antenna) connected and set DRIVE to 0. It
costs nothing and covers mistakes such as starting plain `./sbitx` by accident.

## One-time setup on the Pi

```bash
cd ~/sbitx && git fetch origin claude/gallant-bell-122xz6 && git checkout claude/gallant-bell-122xz6
```

```bash
./build sbitx
```

```bash
echolink/preflight.sh
```

`preflight.sh` changes nothing. It should show cards 1 and 2 as `Loopback`, a Chromium
binary, and BCM 23 at `lo`.

The first `echolink/start.sh` opens Chromium with its own profile
(`~/.config/sbitx-echolink-chromium`). Log in to EchoLink there once, with a validated
callsign; the login is remembered. The microphone permission is granted automatically.

## Running

```bash
echolink/start.sh --replace -f
```

- `--replace` stops an sbitx that is already running (two cannot share the codec).
- Anything else (`-f` here, for full screen) is passed to sbitx.
- `--no-browser` starts only sbitx and the PTT bridge.

The script starts sbitx on 12.250.000 USB with a 200 to 3400 Hz filter, then the PTT
bridge, then Chromium. Connect to a station in the EchoLink window, then use the radio:
hold the hand mic PTT to talk, release to listen.

To end, close sbitx or run:

```bash
echolink/stop.sh
```

Then start sbitx the usual way. Nothing persists.

While it runs, the script makes the two loopbacks the default PulseAudio/PipeWire output
and input, because EchoLink Web always uses the default devices. `stop.sh` puts the old
defaults back and unloads the two modules it loaded. Other programs that play sound in
that time are also heard through the sBitx receiver. With no sound server, Chromium is
pointed at the ALSA devices directly.

## SvxLink instead of the browser

`start.sh --svxlink` uses [SvxLink](https://www.svxlink.org/) as the EchoLink client.
SvxLink is built to sit between a radio and EchoLink, and it has a squelch input that is
just a file to write to. sbitx writes `O` there when the PTT goes down and `Z` when it
comes up. There is no browser, no PTT bridge and no change to the PulseAudio/PipeWire
defaults; SvxLink opens the two loopbacks itself.

What it costs:

- **Network.** SvxLink speaks the native EchoLink protocol: TCP 5200 outbound, and UDP
  5198 and 5199 in both directions. On a home network that usually means forwarding UDP
  5198 and 5199 to the Pi on the router, or using an EchoLink proxy. The browser needs
  only HTTPS. Whether it works on your network without forwarding is the first thing to
  try; it could not be tested in development.
- **No screen for choosing a station.** You connect by node number.

Install it once, and stop the service the package starts (with its stock settings it
would open the radio's sound card):

```bash
sudo apt install svxlink-server
```

```bash
sudo systemctl disable --now svxlink
```

Run:

```bash
echolink/start.sh --svxlink --connect 9999 --replace -f
```

The first run creates `~/.config/sbitx-echolink/station.conf` and stops. Put your
EchoLink callsign and password in it and run the command again. Only one program can be
logged in with a callsign at a time, so log out of the EchoLink phone app and web page.

`--connect 9999` keeps SvxLink connected to the echo test server: it dials once logged in
and again every 30 seconds for as long as the connection is down. The terminal shows each
change (`CONNECTING`, `CONNECTED`, `DISCONNECTED`) as it happens.

Without `--connect`, or to look at what is going on:

```bash
echolink/svx.sh connect 9999
```

```bash
echolink/svx.sh disconnect
```

```bash
echolink/svx.sh status
```

After a `disconnect`, a station given with `--connect` is dialled again within 30 seconds;
start without `--connect` to choose stations by hand.

Node numbers need 4 digits or more. `connect` waits for SvxLink to report the connection
and tries up to four times. `status` shows SvxLink's log: `EchoLink directory status
changed to ON` is a successful login, `EchoLink QSO state changed to CONNECTED` a
successful connection.

If the login works but the connection stays at `CONNECTING`, SvxLink asked and got no
answer. The usual reasons, most likely first:

1. The login is too fresh for the other station to know about it. Wait a minute and run
   `echolink/svx.sh connect NODE` again.
2. The same callsign is logged in somewhere else (the EchoLink phone app, EchoLink Web in
   a browser). Log out there.
3. The replies do not get back to the Pi. Forward UDP ports 5198 and 5199 to the Pi in
   the router (or, if the router allows it, `upnpc -r 5198 UDP 5199 UDP` from the
   `miniupnpc` package). EchoLink also asks for only one EchoLink station per public
   address, so close EchoLink on other devices on the same network.

To see which it is:

```bash
echolink/svx.sh net
```

It lists the router's port forwards, then counts EchoLink packets going out and coming
back for 45 seconds (it asks for sudo). "Nothing comes back" with a forward in place
means the router is not the last obstacle (a provider that shares one public address
between customers, or a second router), and forwarding cannot fix that.

The way round a network that cannot be changed is an EchoLink proxy, which needs only an
ordinary outgoing connection (TCP port 8100). EchoLink publishes a list of public ones
(echolink.org/proxylist.jsp). To use one:

```
echolink/svx.sh proxy auto
echolink/start.sh --svxlink --connect 9999 --replace
```

`proxy auto` writes `PROXY_SERVER=auto` into `~/.config/sbitx-echolink/station.conf`. At
every start, `start.sh` then reads the list, tries a few of the proxies marked `Ready` and
uses the one that answers quickest. A public proxy serves one station at a time and is
meant for short sessions, which is why it is chosen afresh each time; if the login fails,
somebody else probably took the proxy in the meantime, and starting again picks another.
`echolink/svx.sh proxy off` goes back to a direct connection. To use a particular proxy
(your own, or a friend's), put it in the station file instead:

```
PROXY_SERVER=host address
PROXY_PORT=8100
PROXY_PASSWORD=PUBLIC
```

The other way round is the browser client (`start.sh` without `--svxlink`).

If you hear nothing, split the problem with the local echo test. It uses no EchoLink
login and no network: SvxLink records while the PTT is down and plays it back on release.

```bash
echolink/start.sh --svxlink --parrot --replace -f
```

```bash
echolink/svx.sh diag
```

If your words come back, the radio, the loopbacks and SvxLink are fine and the fault is
on the network side. If not, `diag` shows which half failed: whether SvxLink saw the PTT,
whether it played anything towards the radio, and who has each sound device open.

How it behaves:

- A PTT pressed while the other station is talking takes effect when they stop.
- One transmission can last 5 minutes (`SQL_TIMEOUT` in `echolink/common.sh`).
- Nobody can call in: incoming connections are rejected.
- The Debian package has no voice prompts, so SvxLink says nothing itself and logs a
  warning for each missing clip. That is harmless.

The checks below apply unchanged; for checks 2 and 3 SvxLink must not be running, so use
the browser variant with `--no-browser` for those.

## Checks on the Pi

Do these once before the event. None of them was possible in development: there was no
Pi to test on.

**1. The T/R line stays low.** With EchoLink mode running, hold the PTT and run:

```bash
pinctrl get 23
```

(`raspi-gpio get 23` on older systems.) It must say `lo`. The relay must not click and the
supply current must not rise. The screen shows `TX` with 0.0 W.

**2. Mic out, and silence when listening.** Record what EchoLink would hear, speaking with
the PTT held for the first few seconds and released for the rest:

```bash
arecord -D plughw:1,1 -f S32_LE -r 48000 -c 2 -d 10 /tmp/mic.wav
```

```bash
aplay /tmp/mic.wav
```

Run this with `--no-browser` so that the device is free. Your voice should be there only
while the PTT was held, and the waterfall should show it. If the mic is dead in this mode
(possible if the board powers the mic from the switched transmit supply; the code gives
no sign that it does), plug in a USB headset: sbitx uses its mic instead.

`echolink/preflight.sh --mic` (with sbitx closed) measures the mic level directly.

**3. Receive.** Still with `--no-browser`, play a tone into the other loopback:

```bash
speaker-test -D plughw:2,0 -c 2 -r 48000 -F S32_LE -t sine -f 1000 -l 1
```

A line appears 1 kHz above the dial on the waterfall, the S-meter rises and the tone is in
the speaker. Hold the PTT: the speaker goes quiet.

**4. End to end.** In EchoLink connect to `*ECHOTEST*` (node 9999). Hold the PTT, speak,
release. The test server plays your words back: they should come out of the sBitx speaker
with the waterfall moving, and with no howl or echo.

## How PTT reaches EchoLink

With SvxLink: sbitx writes `O`/`Z` to SvxLink's squelch PTY (`SBITX_EL_SQL_PTY`, set by
`start.sh --svxlink`) within 11 ms of a change and four times a second in between, so a
restarted SvxLink picks the state up. The rest of this section is about the browser.

sbitx sends `PTT 1` or `PTT 0` to UDP 127.0.0.1:47800 on every change and four times a
second in between. `ptt_bridge.py` talks to Chromium over its remote-debugging port (9222,
local only) and calls the page's own `startMicrophone()` and `stopMicrophone()`. No key
presses are involved, so it does not matter which window has the focus.

- The hand mic PTT is debounced: 40 ms.
- EchoLink refuses to transmit while the other station is talking. The bridge keeps
  trying while the PTT is held and starts as soon as the channel is free.
- EchoLink Web stops a transmission after 2 minutes. Release and press again.
- If sbitx stops or crashes with the PTT down, the bridge releases EchoLink after 1 second.
- The Space bar and the Transmit button in the EchoLink window still work, but EchoLink
  then sends silence, because sbitx only passes mic audio while its own PTT is down.

For another client such as `qtel`, give the commands to run on press and release:

```bash
ECHOLINK_PTT_DOWN='xdotool keydown ctrl' ECHOLINK_PTT_UP='xdotool keyup ctrl' echolink/start.sh --replace --no-browser -f
```

Point the client's audio at `plughw:2,0` (speaker) and `plughw:1,1` (microphone). This
route depends on window focus and was not tested.

## Adjusting levels

The MIC and VOLUME controls on the radio work as usual. The rest are environment
variables read at start, in dB:

| Variable | Default | Effect |
|---|---|---|
| `SBITX_EL_SIG_DB` | 0 | EchoLink audio level into the receiver (waterfall brightness, S-meter) |
| `SBITX_EL_NOISE_DB` | 0 | level of the synthetic band noise; -100 removes it |
| `SBITX_EL_AGC_MAX_DB` | 6 | how far the AGC may raise the gain in pauses; higher brings the hiss up between overs |
| `SBITX_EL_MIC_DB` | 22 | mic gain towards EchoLink, on top of the MIC control |

```bash
SBITX_EL_MIC_DB=28 echolink/start.sh --replace -f
```

## If something is wrong

Logs are in `$XDG_RUNTIME_DIR/sbitx-echolink/` (`sbitx.log`, `bridge.log`, `chromium.log`).

| Symptom | Look at |
|---|---|
| No received audio, flat waterfall | EchoLink Web, Settings: the output device should be the default. `pactl info` should show `echolink_to_sbitx` as default sink. |
| SvxLink: no login, or no connection | `echolink/svx.sh status`. `Directory server communications error` is the network or the login; a connection that stays `CONNECTING` and then drops is the UDP ports. |
| EchoLink does not go to transmit | `bridge.log` has a line per PTT change and EchoLink's answer: `loggedout` and `notconnected` mean what they say, `nopage` or `no Chromium tab` means the bridge cannot reach the EchoLink page (Chromium was not started by `start.sh`, or the page is still loading), `busy` means the other station is talking. |
| EchoLink transmits but the other side hears nothing | Check 2 above. Then EchoLink Web, Settings: the input device should be the default. `pactl info` should show `echolink_from_sbitx` as default source. |
| Choppy audio | `pactl list short modules` should show the two `module-alsa-*` lines; other heavy programs on the Pi. |

## Tests

Both run without a radio.

```bash
sim/build.sh --deps && sim/test_echolink.py
```

builds sbitx against stand-in hardware and checks the safety interlock, both audio paths
and the PTT signal to SvxLink (see `sim/README.md`).

```bash
echolink/test_ptt_bridge.py --live
```

runs the bridge against a mock page in headless Chromium, and with `--live` also checks
that the real EchoLink page still has the functions the bridge calls.
