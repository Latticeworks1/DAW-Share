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

1. One person presses Start a session and reads out the six-character code.
2. The other presses Join with a code, types it and presses Connect.
3. Both windows then show Connected. A code works once and expires after ten minutes.
4. Either side presses Send file (or drops a file on the window). The other side sees the name, type and size and chooses Accept or Decline; nothing is written before Accept. Accepted files are saved in `~/Music/DAW Share` and are listed in the window, from which they can be dragged onto a track.

The code is needed once. If either side quits, disconnects or loses the network, both reconnect from the saved pairing: leave the window open, or press Reconnect later. Each side keeps its own certificate and the other side's description in `pairing.json` in the user application data folder, and only the paired machine can reconnect. A change of public address on both sides requires new codes.

## Go live

Put the plugin last on the master bus and press Go live. The other person accepts once and then hears your output until you press Stop live, with no time limit and no file written. The audio is uncompressed 32-bit float stereo at your project's sample rate, about 3.1 Mbit/s at 48 kHz, on a channel that resends lost packets. When both sides run at the same sample rate the samples arrive unaltered; otherwise they are resampled with a windowed sinc. A 96 kbit/s preview travels alongside, and the listener plays it wherever the uncompressed audio has not arrived in time, so a slow moment lowers the quality and the sound continues. Playback starts a quarter of a second behind, lengthens the delay up to one second if it runs short, and corrects it during quiet passages. On a slow connection the sender's window says that parts play at preview quality. Both people need a version with this preview; an earlier one does not receive live audio from it, or send live audio to it.

## Record and send

Put the plugin on the master bus (or on the one track you want heard), press Record, play, and press Stop and send. The other person accepts once, then hears a lower-quality preview while you record and receives the full recording (32-bit float WAV) when you stop. Your copies stay in `~/Music/DAW Share/My takes`, and a take that cannot be delivered waits there until the connection returns. A take is limited to 30 minutes. The preview is for listening, not for playing together, because of the network and buffering delay. The standalone app can listen but cannot record. Both people need 0.5.0 or later.

## While your DAW is in the background

Live audio and recording previews are normally heard through the plugin. When the DAW stops processing it, for example because FL Studio's Auto close setting released the audio device, DAW Share plays them on your computer's default output and returns them to the DAW when processing resumes. On Windows this happens only while another program is in front. Your own live audio and recordings come from the DAW, so they pause while it is stopped and the window says so. To avoid that, turn off Auto close in FL Studio's Audio settings and Smart disable in the DAW Share wrapper menu.

## Connection

The code server in `server/` only swaps the two connection descriptions, which include both public IP addresses, and keeps them in memory for up to ten minutes; files and audio never pass through it. A public STUN server reports your public address. If the code server cannot be reached, the host window shows a long code instead, which the other side pastes into the same box and answers with a reply code. The connection is encrypted by DTLS, each file is verified with SHA-256, data beyond the announced size is rejected, and file names from the other side are reduced to a plain name. A direct path is required: IPv6 on both machines is the usual way, and some routers allow it over IPv4. If no path exists the window keeps trying and says so.

## Build

Requires CMake 3.22+, a C++17 toolchain, JUCE 8.0.15, libdatachannel, Opus and OpenSSL 3 (linked statically).

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DJUCE_SOURCE_DIR=/path/to/JUCE \
  -DLIBDATACHANNEL_SOURCE_DIR=/path/to/libdatachannel
cmake --build build --parallel 8
ctest --test-dir build --output-on-failure
```

Without the two source-directory options CMake fetches the pinned releases. On macOS OpenSSL is taken from `/opt/homebrew/opt/openssl@3` unless `OPENSSL_ROOT_DIR` is set. Artifacts are in `build/DawShare_artefacts/Debug/`. Plugins are not installed or signed by the build.

## Structure

- `src/Transfer.*`: connection setup after libdatachannel's copy-paste example, pasted-code encoding, chunked sending with backpressure, incremental SHA-256, receiving to disk.
- `src/PluginProcessor.*`: audio passthrough, plus ownership of the connection so a transfer survives the host closing and reopening the editor. Network and disk work never run in `processBlock`.
- `src/PluginEditor.*`: native interface (no web view).
- `src/Live.h`: capture, take recording, the Opus preview and the listener's timeline.
- `src/Playback.h`: playback of incoming audio while the DAW is not calling the plugin.
- `src/Pairing.h`: the saved identity and descriptions used to reconnect.
- `tests/transfer_test.cpp`: two peers in one process exchange codes and move a generated file; pass a size in MiB as the first argument.
- `tests/processor_test.cpp`: two processors driven through the editor's calls, including a host `reset()` during an open connection.

## Limits

- One file is sent at a time per direction; there is no resume after a dropped connection.
- File types are not inspected or restricted, so accept only files you expect.
- A transfer ends if the DAW unloads the plugin instance or the app quits.
- Measured on one machine over loopback: 200 MiB at about 28 MiB/s and 2 GiB at about 23 MiB/s. Windows and macOS builds are tested in CI. Transfers between two real networks and use inside a running DAW are untested.
