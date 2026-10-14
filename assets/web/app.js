import { createService, MAX_BYTES } from "./puter-service.js";

const $ = (id) => document.getElementById(id);
const embedded = Boolean(window.__JUCE__?.backend);
let stageFile;
let nativeSignIn;
let nativeCancelSignIn;
let service;
let view = "mine";
let busy = false;
let connected = false;
const nativeQueue = [];

function drainImports() {
  if (busy || !connected || !nativeQueue.length) return;
  const payload = nativeQueue.shift();
  run(async () => {
    const bytes = Uint8Array.from(atob(payload.base64), (value) => value.charCodeAt(0));
    if (bytes.length > MAX_BYTES) throw new Error("File exceeds 64 MiB.");
    await upload([new File([bytes], payload.name)]);
  });
}

function status(message, error = false) {
  $("status").textContent = message;
  $("status").classList.toggle("error", error);
}
async function run(action) {
  if (busy) return status("A transfer is already in progress. Please wait.");
  busy = true;
  document.querySelectorAll("button").forEach((button) => { button.disabled = true; });
  try { await action(); }
  catch (error) { status(error.message || error.msg || "Puter request failed.", true); }
  finally {
    busy = false;
    document.querySelectorAll("button").forEach((button) => { button.disabled = false; });
    $("cancel-signin").hidden = true;
    drainImports();
  }
}

function button(text, action) {
  const node = document.createElement("button");
  node.textContent = text;
  node.addEventListener("click", () => run(action));
  return node;
}
function blobBase64(blob) {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => resolve(reader.result.split(",")[1]);
    reader.onerror = () => reject(new Error("Could not read file."));
    reader.readAsDataURL(blob);
  });
}

async function refresh() {
  const files = view === "mine" ? await service.listMine() : await service.listShared();
  $("list").replaceChildren();
  $("list-title").textContent = view === "mine" ? "My uploads" : "Shared with me";
  $("count").textContent = `${files.length} items`;
  for (const file of files) {
    const row = document.createElement("div");
    row.className = "file";
    const label = document.createElement("div");
    label.className = "file-name";
    label.textContent = file.name;
    const details = document.createElement("small");
    details.textContent = file.isDir ? "Folder · open in Puter" : `${((file.size || 0) / 1024 / 1024).toFixed(2)} MiB`;
    label.append(details);
    row.append(label);
    if (!file.isDir) row.append(button(embedded ? "Stage for DAW" : "Download", async () => {
      status(`Downloading ${file.name}…`);
      const blob = await service.read(file.path);
      if (embedded) {
        const result = await stageFile(file.name, await blobBase64(blob));
        if (result?.error) throw new Error(result.error);
        status(`${file.name} is ready. Drag the native bar below into your DAW.`);
      } else {
        const url = URL.createObjectURL(blob);
        const link = document.createElement("a");
        link.href = url; link.download = file.name; link.click();
        setTimeout(() => URL.revokeObjectURL(url), 60000);
        status(`Downloaded ${file.name}.`);
      }
    }));
    if (view === "mine") row.append(button("Share", async () => {
      const shares = await service.share(file.path, $("recipient").value);
      status(shares.some((share) => share.pending) ? "Invitation sent. Access starts after the recipient confirms their Puter account." : `Shared ${file.name} with read access.`);
    }));
    $("list").append(row);
  }
  if (!files.length) $("list").textContent = view === "mine" ? "Upload your first file to start sharing." : "No accessible shares. App-scoped tokens only show files granted to this app.";
}

async function finishConnect() {
  try {
    const user = await window.puter.auth.getUser();
    service = createService(window.puter);
    await service.ensureFolder();
    await refresh();
    connected = true;
    $("account").textContent = user.username;
    $("auth").hidden = true;
    $("workspace").hidden = false;
    status("Connected. Drop files to upload or share with a collaborator.");
  } catch (error) {
    window.puter.setAuthToken(null);
    throw error;
  }
}
async function upload(files) {
  if (!connected) throw new Error("Connect to Puter before dropping files.");
  status("Uploading to Puter…");
  try { await service.upload(files); }
  catch (error) {
    // Successful files remain visible if a later file in the batch failed.
    try { await refresh(); } catch { /* Keep the original upload error. */ }
    throw error;
  }
  view = "mine";
  updateTabs();
  await refresh();
  status("Upload complete. Select a collaborator to share.");
}
function updateTabs() {
  $("mine").classList.toggle("active", view === "mine");
  $("shared").classList.toggle("active", view === "shared");
}

$("token-form").addEventListener("submit", (event) => {
  event.preventDefault();
  const token = $("token").value.trim();
  $("token").value = "";
  run(async () => { window.puter.setAuthToken(token); await finishConnect(); });
});
async function signIn(mode) {
  if (embedded) {
    const external = mode === "browser";
    status(external ? "Your browser will open Puter. Choose Google or another available provider, then approve access. This plugin will connect automatically." : "Complete sign-in and approve access in the Puter pane.");
    $("cancel-signin").hidden = !external;
    $("cancel-signin").disabled = false;
    const result = await nativeSignIn(mode);
    if (result?.error) throw new Error(result.error);
    if (typeof result !== "string" || !result) throw new Error("Puter did not return a token.");
    window.puter.setAuthToken(result);
  } else {
    await window.puter.auth.signIn(); // Trigger synchronously from the user's click.
  }
  await finishConnect();
}
$("signin").addEventListener("click", () => run(() => signIn("browser")));
$("embedded-signin").addEventListener("click", () => run(() => signIn("embedded")));
$("cancel-signin").addEventListener("click", async () => {
  $("cancel-signin").disabled = true;
  try { await nativeCancelSignIn(); }
  catch { status("Could not cancel sign-in. Close and reopen the editor.", true); }
});
$("disconnect").addEventListener("click", () => {
  window.puter.setAuthToken(null);
  connected = false;
  nativeQueue.length = 0;
  service = null;
  $("list").replaceChildren();
  $("recipient").value = "";
  $("auth").hidden = false;
  $("workspace").hidden = true;
  $("account").textContent = "Offline";
  status("Disconnected.");
});
for (const tab of ["mine", "shared"]) $(tab).addEventListener("click", () => run(async () => {
  view = tab; updateTabs(); await refresh(); status("Files refreshed.");
}));
$("refresh").addEventListener("click", () => run(async () => { await refresh(); status("Files refreshed."); }));
$("files").addEventListener("change", (event) => {
  const files = Array.from(event.target.files);
  event.target.value = "";
  run(() => upload(files));
});
$("drop").addEventListener("keydown", (event) => {
  if (event.key === "Enter" || event.key === " ") { event.preventDefault(); $("files").click(); }
});
// Prevent dropped files from navigating the embedded browser.
for (const name of ["dragover", "drop"]) document.addEventListener(name, (event) => event.preventDefault());
$("drop").addEventListener("dragover", () => $("drop").classList.add("over"));
$("drop").addEventListener("dragleave", () => $("drop").classList.remove("over"));
$("drop").addEventListener("drop", (event) => {
  $("drop").classList.remove("over");
  run(() => upload(Array.from(event.dataTransfer.files)));
});

async function start() {
  // Puter's SDK stores tokens. Provide memory storage so the editor never saves them to disk.
  for (const key of ["localStorage", "sessionStorage"]) {
    const values = new Map();
    Object.defineProperty(window, key, { configurable: true, value: {
      getItem: (name) => values.get(name) ?? null,
      setItem: (name, value) => values.set(name, String(value)),
      removeItem: (name) => values.delete(name), clear: () => values.clear(),
      key: (index) => Array.from(values.keys())[index] ?? null,
      get length() { return values.size; },
    }});
  }
  if (embedded) {
    const juce = await import("./juce/index.js");
    stageFile = juce.getNativeFunction("stageFile");
    nativeSignIn = juce.getNativeFunction("signIn");
    nativeCancelSignIn = juce.getNativeFunction("cancelSignIn");
    $("signin").hidden = false;
    $("embedded-signin").hidden = false;
    window.__JUCE__.backend.addEventListener("browserSignInStarted", () => {
      $("cancel-signin").hidden = false;
      $("cancel-signin").disabled = false;
      status("Provider sign-in moved to your browser. Choose your provider on Puter and approve access; the plugin will connect automatically.");
    });
    $("auth-note").textContent = "Google and other provider sign-ins use your browser and return here automatically. Direct Puter account sign-in is also available inside the plugin.";
    window.__JUCE__.backend.addEventListener("nativeFiles", (payload) => {
      if (payload.error) return status(payload.error, true);
      if (!connected) return status("Connect first, then drop again.", true);
      nativeQueue.push(payload);
      drainImports();
    });
  } else {
    $("signin").hidden = false;
    $("auth-note").textContent = "Browser preview: sign in with Puter, or paste a token. Native DAW drag-out is available in the plugin build.";
  }
  await new Promise((resolve, reject) => {
    const script = document.createElement("script");
    const timer = setTimeout(() => reject(new Error("Puter SDK timed out. Check your connection and reload the editor.")), 20000);
    script.src = "https://js.puter.com/v2/";
    script.onload = () => { clearTimeout(timer); resolve(); };
    script.onerror = () => { clearTimeout(timer); reject(new Error("Cannot load Puter. Check your connection and reload the editor.")); };
    document.head.append(script);
  });
  service = createService(window.puter);
  $("connect").disabled = false;
  $("signin").disabled = false;
  $("embedded-signin").disabled = false;
  status("Connect your Puter account to begin.");
}
start().catch((error) => status(error.message, true));
