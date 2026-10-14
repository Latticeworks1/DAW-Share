# Puter DAW Share

JUCE 8 scaffold for sharing stems, MIDI, presets and project files inside a DAW. Builds VST3 and Standalone; macOS also builds AU (for Logic and GarageBand).

The editor uses JUCE's `WebBrowserComponent`: WKWebView on macOS, WebView2 on Windows and WebKitGTK on Linux. “jucewebkit” is interpreted here as JUCE's native WebKit-backed browser, rather than a separate third-party module.

## Build

Requires CMake 3.22+, a C++17 toolchain, and JUCE 8.0.15. Without `JUCE_SOURCE_DIR`, CMake fetches the pinned JUCE release from GitHub.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel 4
```

This machine has a local JUCE checkout, so the scaffold was built with:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DJUCE_SOURCE_DIR=/Users/m1a4xnetworkprobe./NeuralNote/ThirdParty/JUCE
cmake --build build --parallel 4
```

Artifacts are in `build/PuterDawShare_artefacts/Debug/`:

- `VST3/Puter DAW Share.vst3`
- `AU/Puter DAW Share.component` (macOS)
- `Standalone/Puter DAW Share.app` (macOS)

Copy the VST3 bundle to your DAW's plugin directory (`~/Library/Audio/Plug-Ins/VST3` on macOS), then rescan. For Logic or GarageBand, use the AU bundle in `~/Library/Audio/Plug-Ins/Components`. The build does not install or overwrite plugins automatically. These are development builds; distribution signing and notarization are not configured.

On Windows, install the WebView2 runtime and provide the WebView2 SDK to CMake (JUCE's `FindWebView2` module). On Linux, install JUCE's compiler, audio, graphics and WebKitGTK development dependencies. Only the local macOS build has been verified.

## Connect and share

1. Click **Sign in with Puter · Google & others**. Your default browser opens Puter. Choose Google or any other provider Puter offers, finish signing in, then approve access. A temporary localhost callback automatically reconnects the plugin. The success page tells you to return to the plugin; close the browser tab when finished. **Cancel sign-in** is available in the plugin while waiting.
2. Alternatively, create a Puter API token using [Puter's token setup instructions](https://developer.puter.com/tutorials/puter-auth-token/), paste it into the password field and click **Connect**. Delivered tokens stay in the sharing UI's in-memory storage and are not saved to DAW state or configuration files. Closing the editor requires reconnecting. The separate Puter pane uses the system WebView's cookie/storage profile, which may remember your Puter website login.
3. Drop a file onto the web drop zone, or onto the native bar at the top. The native **Choose files** button also supports multiple files. DAWs that do not export actual files during a drag must first bounce/export the material to disk.
4. Enter a collaborator's Puter username or email, then click **Share** beside a file. Sharing grants read access; there is no public-link publishing. [Puter sharing API](https://docs.puter.com/FS/share/).
5. Click **Shared with me** to list accessible incoming shares. App-scoped tokens only list resources that Puter has granted to that app; shares visible in the Puter desktop may need an explicit app permission grant. Folder browsing is not implemented.
6. Click **Stage for DAW** beside a cloud file. After download completes, drag the native bar at the bottom into an audio/MIDI track or your DAW's file browser. The receiving host decides which file types it can import.

Uploads use Puter-managed storage in `daw-share` within the token's filesystem scope. Existing filenames are deduplicated instead of overwritten. No separate backend server or developer-owned storage credentials are required. [Puter upload API](https://docs.puter.com/FS/upload/).

The **Open Puter** button opens Puter's website inside the plugin. **Back**, **Forward**, **Reload** and **Return to files / cancel sign-in** control that pane. Ordinary Puter links that request a new window open in the same pane; third-party sites are blocked. Puter apps hosted on other domains are not currently navigable here. A Cloudflare challenge frame is allowed for account sign-in. **Use embedded Puter sign-in** is available for direct Puter account sign-in. During an embedded attempt, **Google / browser** moves sign-in to your default browser; navigation to recognized Google, Apple, Microsoft, GitHub or Discord account pages also starts that handoff. The provider must still be offered and configured by Puter.

Both sign-in modes use Puter's [`action=authme` redirect contract](https://github.com/HeyPuter/puter/blob/main/src/gui/src/util/authmeGrant.js). Browser sign-in opens a listener bound only to `127.0.0.1` on an OS-assigned port and returns to `/puter-daw-share/auth/<random-nonce>`. A worker validates the method, Host header, exact nonce path and single nonempty token; unrelated or malformed requests do not complete the attempt. The success response omits the token, disables caching, and replaces the browser's displayed callback URL with `/complete`. The listener stops after success, cancellation, editor closure or a three-minute timeout. Closing the browser tab without returning does not signal the plugin; cancel in the plugin or wait for timeout.

Embedded sign-in instead uses a random callback path under `https://puter-daw-share.invalid/auth/`, which is intercepted and cancelled before any callback request. The sharing UI remains loaded while hidden so its pending sign-in promise receives the token after returning. Neither mode exposes the native file bridge to Puter or provider pages. Stale returns cannot finish a new attempt; switching modes creates a new nonce.

This requests Puter's default API-access token, not the optional account-management session token. Puter presents its own consent screen, and the sharing UI checks the returned identity through `getUser()` before listing files. The issued API token can still have broad filesystem access; it is not an app-scoped OAuth grant. Disconnect clears the plugin's token but does not revoke the issued Puter API token or log out the separate website session.

Google's OAuth policy [disallows app-controlled embedded browsers](https://developers.google.com/identity/protocols/oauth2/policies). Google and other provider popups therefore run in your real browser, where Puter preserves its provider popup/opener relationships. There is no custom Google OAuth client or user-agent spoofing in this plugin. It receives the Puter API-access token after Puter finishes provider authentication, rather than a Google access token. Live provider sign-in still needs an account check; the automated callback tests use synthetic tokens.

## Browser preview and tests

```sh
npm run preview
# Visit http://127.0.0.1:5175
npm test
ctest --test-dir build --output-on-failure
```

The preview supports Puter's normal click-triggered sign-in popup and browser downloads. Native file selection, embedded Puter navigation and DAW drag-out require the compiled plugin. There are no npm dependencies to install. JavaScript tests exercise transfer limits, disconnected requests, read-only sharing, pagination, concurrent folder creation and filename preservation against mocked Puter APIs. The native CTest checks navigation origins, provider handoff origins, callback paths, encoding, stale/nonmatching returns, duplicate tokens, Host headers, successful real-socket returns and timeout. Socket tests require permission to listen on localhost. Disable the native test target with `-DBUILD_TESTING=OFF` if needed.

## Structure and limitations

- `src/PluginProcessor.*`: mono/stereo audio passthrough. No network, disk I/O or allocations in `processBlock`.
- `src/PluginEditor.*`: embedded assets, native imports, a worker thread for disk I/O, persistent download cache and native external file drag.
- `src/PuterBrowser.h` and `src/AuthNavigation.h`: a separate browser without native integration, Puter navigation policy and validated sign-in return handling.
- `src/LoopbackAuth.*`: a short-lived localhost listener for system-browser provider sign-in and automatic session return.
- `assets/web/`: HTML/CSS/JS editor and Puter SDK service.
- `tests/web/`: Node's built-in test runner.

This scaffold limits files to 64 MiB and transfers bytes across the native bridge as base64. Large production stems need chunked streaming, progress and cancellation. Multiple native imports are queued; partial upload success remains in Puter even if a later file fails. The Puter SDK is loaded from `https://js.puter.com/v2/` at runtime and requires internet access; its version is not frozen by this project.

Staged files remain in JUCE's application-data directory under `PuterDawShare/Cache/<editor-id>/<file-id>/` after the editor closes, because some DAWs retain a reference to the source. On macOS this is `~/Library/PuterDawShare/Cache/`. Manage this cache manually only after consolidating any DAW projects that reference it. Repeated staging creates separate files and consumes disk space.

Live Puter authentication, uploads, cross-account permissions and drag/drop into a particular DAW require your account and a manual host check; unit tests do not prove those integrations. JUCE's license applies to the framework and bundled JUCE JavaScript; consult its terms before distributing a plugin.
