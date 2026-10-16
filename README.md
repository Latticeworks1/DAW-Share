# DAW Share

Direct file transfer between two people from inside a DAW. Builds VST3 and Standalone with JUCE 8; macOS also builds AU. Files travel peer to peer over a WebRTC data channel (libdatachannel, STUN only). There is no account, no server, no cloud storage and no relay, so the only size limit is free disk space.

<p align="center">
  <a href="https://github.com/Latticeworks1/DAW-Share/releases/latest/download/DAW-Share-windows.zip"><img src="https://img.shields.io/badge/Download%20for%20Windows-0078D6?style=for-the-badge" alt="Download for Windows"></a>
  <a href="https://github.com/Latticeworks1/DAW-Share/releases/latest/download/DAW-Share-macos-arm64.zip"><img src="https://img.shields.io/badge/Download%20for%20macOS%20(Apple%20silicon)-555555?style=for-the-badge" alt="Download for macOS Apple silicon"></a>
  <a href="https://github.com/Latticeworks1/DAW-Share/releases/latest/download/DAW-Share-macos-x86_64.zip"><img src="https://img.shields.io/badge/Download%20for%20macOS%20(Intel)-555555?style=for-the-badge" alt="Download for macOS Intel"></a>
</p>

## Install

Each zip holds the VST3 and a standalone app (macOS also holds the AU). Copy the VST3 to `/Library/Audio/Plug-Ins/VST3` (macOS) or `C:\Program Files\Common Files\VST3` (Windows), then rescan plugins in the DAW. The macOS builds are ad-hoc signed and not notarized, so clear the quarantine flag after unzipping:

```sh
xattr -cr "DAW Share.app" "DAW Share.vst3" "DAW Share.component"
```

Windows may show a SmartScreen prompt for the standalone exe; choose More info, then Run anyway.

## Use

1. One person presses Host and sends the code shown to the other person by any messenger.
2. The other person copies that code, presses Join, then Paste code and connects. A reply code appears; they send it back.
3. The host copies the reply code and presses Paste reply code. Both windows show a direct connection.
4. Either side presses Send file (or drops a file on the window). Received files are saved in `~/Music/DAW Share` and appear under a DRAG TO TRACK handle that can be dragged into a DAW track.

Codes are about 1,000 characters and contain the session description with the public addresses found through Google's STUN server. Anyone holding a code can attempt to connect, so share it only with the intended person. The connection is encrypted by DTLS, each file is verified with SHA-256 before it is kept, and file names from the wire are reduced to a plain name before use.

If a direct path cannot be found (for example both peers sit behind symmetric NAT) the window reports that the peer is unreachable. Nothing falls back to a relay, and a selected relay candidate pair is refused.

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
- Received files are accepted without a prompt, because a code is private to the two people who exchanged it.
- A transfer ends if the DAW unloads the plugin instance or the app quits.
- Measured on one machine over loopback: 200 MiB at about 28 MiB/s and 2 GiB at about 23 MiB/s. Other networks, Windows, Linux and use inside a running DAW are untested.
