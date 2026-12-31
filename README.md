# DAW Share

Send files to a friend from inside your DAW.

## Download

Click the button for your computer, open the file, and click through the installer.

<p align="center">
  <a href="https://github.com/Latticeworks1/DAW-Share/releases/latest/download/DAW-Share-windows-setup.exe"><img src="https://img.shields.io/badge/DOWNLOAD%20FOR%20WINDOWS-0078D6?style=for-the-badge" height="56" alt="DOWNLOAD FOR WINDOWS"></a>
</p>
<p align="center">
  <a href="https://github.com/Latticeworks1/DAW-Share/releases/latest/download/DAW-Share-macOS-arm64.pkg"><img src="https://img.shields.io/badge/DOWNLOAD%20FOR%20MAC%20(M1%20or%20newer)-222222?style=for-the-badge" height="48" alt="DOWNLOAD FOR MAC (M1 or newer)"></a>
  <a href="https://github.com/Latticeworks1/DAW-Share/releases/latest/download/DAW-Share-macOS-x86_64.pkg"><img src="https://img.shields.io/badge/DOWNLOAD%20FOR%20OLDER%20INTEL%20MAC-6e7781?style=for-the-badge" height="48" alt="DOWNLOAD FOR OLDER INTEL MAC"></a>
</p>

Then restart your DAW (or rescan plugins) and load **DAW Share**. On Windows you can also open it from the Start menu without a DAW.

**If your computer warns you** (the installers are not signed): on Windows click *More info*, then *Run anyway*. On a Mac, open *System Settings*, *Privacy & Security*, and click *Open Anyway*.

## Use

1. One person presses Start a Session and reads out the six-character code.
2. The other presses Join with a Code, types it and presses Connect.
3. Both windows then show Connected. A code works once and expires after ten minutes.
4. Either side presses Send file (or drops a file on the window). The other side sees the name, type and size and chooses Accept or Decline; nothing is written before Accept. Accepted files are saved in `~/Music/DAW Share` and are listed in the window, from which they can be dragged onto a track.

The code is needed once. If either side quits, disconnects or loses the network, both reconnect from the saved pairing: leave the window open, or press Reconnect later. Each side keeps its own certificate and the other side's description in `pairing.json` in the user application data folder, and only the paired machine can reconnect. A change of public address on both sides requires new codes.

## Find by username

The first session with someone can also start from a username, where the code server offers it. Both people press Find by Username and sign in with Puter once; a browser window opens for it. One then types the other's Puter username and presses Ask to Sesh. The request appears in the other window with Accept and Decline, and waits up to three minutes. Accepting shows both computers each other's IP address, as a code does. From then on you are on each other's start screen and neither of you needs to be signed in.

The password is entered only on Puter's site. The code server receives a Puter token limited to its own sign-in page, reads the username from it and discards it. Your sign-in is kept on your computer in `pairing-account.json`, next to the saved pairing.

## Go live

Put the plugin last on the master bus and press Go Live. The other person accepts once and then hears your output until you press Stop Live, with no time limit and no file written. The audio is uncompressed 32-bit float stereo at your project's sample rate, about 3.1 Mbit/s at 48 kHz, on a channel that resends lost packets. When both sides run at the same sample rate the samples arrive unaltered; otherwise they are resampled with a windowed sinc. Either side may change its sample rate or audio device while live: the sound returns within two thirds of a second. A 96 kbit/s preview travels alongside, and the listener plays it wherever the uncompressed audio has not arrived in time, so a slow moment lowers the quality and the sound continues. When the connection has no room for the uncompressed audio, a 256 kbit/s Opus stream is sent alone, and uncompressed audio is tried again after one second, then at doubling intervals up to thirty. The listener stays half a second behind, or up to a second if packets arrive less evenly than that, plus two of their DAW's audio blocks; when the delay needs to change, playback crossfades to a nearby point a few hundredths of a second away. The sender's window says "They are hearing your audio" only while the other plugin reports that it is playing it. While you export a project, their audio is left out of the file and nothing is sent, provided your DAW tells plugins that it is exporting. Live audio needs 0.5.2 or later on both sides; if the versions do not match, the window says who has to update. Show Network at the bottom of the window opens a readout, measured each second: whether the audio sent and heard is lossless, upload and download rates, round trip, route, playback delay and the number of dropouts. The line beside it gives your version and build and the version they have.

Either person can press Ask to Pause, for example when the other is in a booth with headphones on. The word PAUSE fills the other plugin window until they press OK or the request is cancelled, and the person asking sees whether that window is open. It does not stop their DAW. Both sides need 0.5.5 or later.

Two people who have connected once with 0.5.7 or later no longer need a code. The start screen lists the people you know by the name they entered, and says who has DAW Share open. Press a name to ask for a session; the request appears in their window, and you connect when they accept. It waits up to three minutes. The list is kept on your computer in `pairing-people.json`, next to the saved pairing.

## Chat, links and videos

Press Chat while you are connected. A panel opens beside the controls where you can type or paste text and links; Return sends and Shift-Return starts a new line. A link shows the title and picture of the page. The computer that sends the link looks them up and sends them along, so receiving a link contacts nobody until you press Open or Play. The site shown under a title is taken from the link itself. A YouTube link plays inside the panel. The video plays on your own computer's output and is not part of what you send live, and the other person starts it on their side. It pauses while a request covers the window. A right click on a message copies it.

Messages go directly between the two computers like everything else, are not saved, and are gone when the plugin or the app closes or when you connect with someone else. A message that did not arrive says so and can be sent again. Both people need 0.5.8 or later. On Windows the player uses the Microsoft Edge WebView2 runtime, which Windows 11 includes; without it, videos open in the browser.

## Record and send

Put the plugin on the master bus (or on the one track you want heard), press Record, play, and press Stop and Send. The other person accepts once, then hears a lower-quality preview while you record and receives the full recording (32-bit float WAV) when you stop. Your copies stay in `~/Music/DAW Share/My takes`, and a take that cannot be delivered waits there until the connection returns. A take is limited to 30 minutes. The preview is for listening, not for playing together, because of the network and buffering delay. The standalone app can listen but cannot record. Both people need 0.5.0 or later.

## Updates

From 0.5.3 on, the window shows an Update button when a newer release is out, or when the person you are connected to has one. The button opens the installer download in your browser; run it and restart your DAW. On Windows, close the DAW before you run it, because a plugin that is open cannot be replaced. If a newer version is installed while the old one is still running, the window says so until you restart. The installer replaces the version you have, and your saved connection and received files are kept. If it finds a second copy in your personal plugin folder, which a DAW may load instead, Windows asks before removing it and the Mac installer moves it to the Trash. To look for updates the window asks GitHub for the latest release when it opens and every six hours; nothing about you is sent beyond the request itself.

To publish an update, run `scripts/release.sh 0.5.4`. It sets the version, tags and pushes; GitHub builds and tests all platforms and publishes the release only if every one passes.

## While your DAW is in the background

Live audio and recording previews are normally heard through the plugin. When the DAW stops processing it, for example because FL Studio's Auto close setting released the audio device, DAW Share plays them on your computer's default output and returns them to the DAW when processing resumes. That output, and the standalone app, follow the computer when its default device changes or is unplugged. On Windows this happens only while another program is in front. Your own live audio and recordings come from the DAW, so they pause while it is stopped and the window says so. To avoid that, turn off Auto close in FL Studio's Audio settings and Smart disable in the DAW Share wrapper menu.

## Connection

The code server in `server/` only swaps the two connection descriptions, which include both public IP addresses, and keeps them in memory for up to ten minutes; files and audio never pass through it. A public STUN server reports your public address. If the code server cannot be reached, the host window shows a long code instead, which the other side pastes into the same box and answers with a reply code. The connection is encrypted by DTLS, each file is verified with SHA-256, data beyond the announced size is rejected, and file names from the other side are reduced to a plain name. A direct path is required: IPv6 on both machines is the usual way, and some routers allow it over IPv4. If no path exists the window keeps trying and says so.

A request between two people who know each other passes through the same server in a box named by a hash of a secret that only the two computers have, so the server sees no names. A request to a username does carry both usernames, and is kept in memory for at most three minutes. While a DAW Share window is open and not connected, it checks for requests every four seconds.

## Build

Requires CMake 3.22+, a C++17 toolchain, JUCE 8.0.15, libdatachannel, Opus and OpenSSL 3 (linked statically).

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DJUCE_SOURCE_DIR=/path/to/JUCE \
  -DLIBDATACHANNEL_SOURCE_DIR=/path/to/libdatachannel
cmake --build build --parallel 8
ctest --test-dir build --output-on-failure
```

Without the two source-directory options CMake fetches the pinned releases. On macOS OpenSSL is taken from `/opt/homebrew/opt/openssl@3` unless `OPENSSL_ROOT_DIR` is set. Artifacts are in `build/DawShare_artefacts/Debug/`. Plugins are not installed or signed by the build. On Windows the YouTube player needs the `Microsoft.Web.WebView2` NuGet package; `JUCE_WEBVIEW2_PACKAGE_LOCATION` names the folder that holds it.

Usernames need two variables on the code server: `DAW_SHARE_SECRET`, a long random string that signs the sessions, and `DAW_SHARE_ORIGIN`, the server URL built into the plugin. Without them the button stays hidden and everything else works. Changing the secret signs everyone out.

## Structure

- `src/Transfer.*`: connection setup after libdatachannel's copy-paste example, pasted-code encoding, chunked sending with backpressure, incremental SHA-256, receiving to disk.
- `src/PluginProcessor.*`: audio passthrough, plus ownership of the connection so a transfer survives the host closing and reopening the editor. Network and disk work never run in `processBlock`.
- `src/PluginEditor.*`: the native interface; `src/Style.h` holds its colours and sizes.
- `src/ChatPanel.*`: the conversation and the YouTube player, which is the only web view.
- `src/Chat.h`: messages, finding links in them, and looking up what a link leads to.
- `src/Live.h`: capture, take recording, the Opus preview and the listener's timeline with its measured delay.
- `src/Playback.h`: playback of incoming audio while the DAW is not calling the plugin.
- `src/People.h`: the people this computer has connected with, and the boxes in which they leave requests.
- `src/Account.h`: signing in through the browser, to be found by username.
- `server/main.py`: codes and requests; `server/friends.py`: the sign-in page and requests between usernames.
- `src/Updates.h`: the check for a newer release and for a second installed copy.
- `src/Pairing.h`: the saved identity and descriptions used to reconnect.
- `tests/transfer_test.cpp`: two peers in one process exchange codes and move a generated file; pass a size in MiB as the first argument.
- `tests/processor_test.cpp`: two processors driven through the editor's calls, including a host `reset()` during an open connection. With `DAW_SHARE_CHECK_WEB=1` it instead looks up real pages and plays a real YouTube video, muted and off the screen.

## Limits

- One file is sent at a time per direction; there is no resume after a dropped connection.
- File types are not inspected or restricted, so accept only files you expect.
- A transfer ends if the DAW unloads the plugin instance or the app quits.
- Measured on one machine over loopback: 200 MiB at about 28 MiB/s and 2 GiB at about 23 MiB/s. Windows and macOS builds are tested in CI. A connection between two real networks has been made; live audio between them is untested.
- `server/test_friends.py`: the username routes on a server on this computer; with the path of ProcessorTest, also two processors that find each other through it.
