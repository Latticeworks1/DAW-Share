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

1. One person presses Host and reads out the six-character code.
2. The other presses Join, types the code and presses Connect. Both windows then show a direct connection.
3. Either side presses Send file (or drops a file on the window). The other side sees the name, type and size and chooses Accept or Decline; nothing is written before Accept. The type is read from the file extension. Accepted files are saved in `~/Music/DAW Share` and appear under a DRAG TO TRACK handle.

## Live

Put the plugin on the master bus (or on the one track you want heard) and press Go live. The other person accepts once, then hears the stream mixed into their own plugin output; the standalone app plays it through the default output. What you stream is also cut into 24-bit WAV clips at two seconds of silence, or when you stop, and each clip arrives on their side ready to drag into a track. Your copies are kept in `~/Music/DAW Share/My clips`.

The live audio is 16-bit stereo, about 1.5 Mbit/s, on a channel that does not resend lost packets; the clips travel over the reliable file channel. The stream is for listening: the delay (100 ms of buffering plus the network) is too long for playing together. The standalone app can listen but cannot stream. Both people need 0.5.0.

A small indicator shows whether the other side offered an IPv6 address and which family the link uses. A code works once and expires after ten minutes. The code server in `server/` only swaps the two connection descriptions, which include both public IP addresses, and keeps them in memory; files never pass through it. The connection is encrypted by DTLS, each file is verified with SHA-256, data beyond the announced size is rejected, and file names from the wire are reduced to a plain name. If the server cannot be reached, the host window shows the long code instead; the joining side needs the server unless the build has it disabled. Build with `-DDAW_SHARE_SERVER=` to use only those.

If a direct path cannot be found (for example both peers sit behind symmetric NAT) the window reports that the peer is unreachable. No relay is configured. IPv6 is used when both machines have it, and the status line shows which family the connection took.

## About

Direct file transfer between two people from inside a DAW. Builds VST3 and Standalone with JUCE 8; macOS also builds AU. Files travel peer to peer over a WebRTC data channel (libdatachannel, STUN only). There is no account, no cloud storage and no relay, so the only size limit is free disk space.

## Manual install

Zips for copying by hand: [Windows](https://github.com/Latticeworks1/DAW-Share/releases/latest/download/DAW-Share-windows.zip), [Mac, M1 or newer](https://github.com/Latticeworks1/DAW-Share/releases/latest/download/DAW-Share-macOS-arm64.zip), [Intel Mac](https://github.com/Latticeworks1/DAW-Share/releases/latest/download/DAW-Share-macOS-x86_64.zip). Older versions are on the [releases page](https://github.com/Latticeworks1/DAW-Share/releases). Both people need version 0.4.0 or later to use short codes.

For a manually unzipped macOS build, clear the quarantine flag:

```sh
xattr -cr "DAW Share.app" "DAW Share.vst3" "DAW Share.component"
```

## Build

Requires CMake 3.22+, a C++17 toolchain, JUCE 8.0.15, libdatachannel and OpenSSL 3 (linked statically).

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
- `tests/transfer_test.cpp`: two peers in one process exchange codes and move a generated file; pass a size in MiB as the first argument.
- `tests/processor_test.cpp`: two processors driven through the editor's calls, including a host `reset()` during an open connection.

## Limits

- One file is sent at a time per direction; there is no resume after a dropped connection.
- File types are not inspected or restricted, so accept only files you expect.
- A transfer ends if the DAW unloads the plugin instance or the app quits.
- Measured on one machine over loopback: 200 MiB at about 28 MiB/s and 2 GiB at about 23 MiB/s. Windows builds are tested in CI on one runner. Transfers between two real networks, Linux and use inside a running DAW are untested.
