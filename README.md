# DAW Share

Direct file transfer between two people from inside a DAW. Builds VST3 and Standalone with JUCE 8; macOS also builds AU. Files travel peer to peer over a WebRTC data channel (libdatachannel, STUN only). There is no account, no server, no cloud storage and no relay, so the only size limit is free disk space.

<p align="center">
  <a href="https://github.com/Latticeworks1/DAW-Share/releases/latest/download/DAW-Share-windows-setup.exe"><img src="https://img.shields.io/badge/Windows%20installer-0078D6?style=for-the-badge" alt="Windows installer"></a>
  <a href="https://github.com/Latticeworks1/DAW-Share/releases/latest/download/DAW-Share-windows.zip"><img src="https://img.shields.io/badge/Windows%20zip-0078D6?style=for-the-badge" alt="Windows zip"></a>
  <a href="https://github.com/Latticeworks1/DAW-Share/releases/latest/download/DAW-Share-macOS-arm64.pkg"><img src="https://img.shields.io/badge/macOS%20installer%20(Apple%20silicon)-555555?style=for-the-badge" alt="macOS installer (Apple silicon)"></a>
  <a href="https://github.com/Latticeworks1/DAW-Share/releases/latest/download/DAW-Share-macOS-x86_64.pkg"><img src="https://img.shields.io/badge/macOS%20installer%20(Intel)-555555?style=for-the-badge" alt="macOS installer (Intel)"></a>
</p>

## Install

On Windows, run `DAW-Share-windows-setup.exe`. It installs the VST3 to `C:\Program Files\Common Files\VST3` and the standalone app with a Start menu entry. On macOS, the pkg installs the VST3, AU and standalone app. Then rescan plugins in the DAW. Zips are provided for manual installation. Nothing is signed with a developer certificate: Windows SmartScreen needs More info, then Run anyway, and macOS needs Open Anyway under Privacy and Security. Both people need version 0.3.0 or later, because older versions cannot exchange files with it.

For a manually unzipped macOS build, clear the quarantine flag:

```sh
xattr -cr "DAW Share.app" "DAW Share.vst3" "DAW Share.component"
```

## Use

1. One person presses Host and sends the code shown to the other person by any messenger.
2. The other person copies that code, presses Join, then Paste code and connects. A reply code appears; they send it back.
3. The host copies the reply code and presses Paste reply code. Both windows show a direct connection.
4. Either side presses Send file (or drops a file on the window). The other side sees the name, type and size and chooses Accept or Decline; nothing is written before Accept. The type is read from the file extension. Accepted files are saved in `~/Music/DAW Share` and appear under a DRAG TO TRACK handle that can be dragged into a DAW track.

Codes are about 1,000 characters and contain the session description with the public addresses found through Google's STUN server. Anyone holding a code can attempt to connect, so share it only with the intended person. The connection is encrypted by DTLS, each file is verified with SHA-256 before it is kept, data beyond the announced size is rejected, and file names from the wire are reduced to a plain name before use.

If a direct path cannot be found (for example both peers sit behind symmetric NAT) the window reports that the peer is unreachable. No relay is configured. IPv6 is used when both machines have it, and the status line shows which family the connection took.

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
