export const MAX_BYTES = 64 * 1024 * 1024;

export function validateFiles(files) {
  const items = Array.from(files);
  if (!items.length) throw new Error("Choose or drop a file first.");
  for (const file of items) {
    if (file.size > MAX_BYTES) throw new Error(`${file.name} exceeds the 64 MiB scaffold limit.`);
    if (!file.name || /[/\\:]/.test(file.name)) throw new Error("Invalid file name.");
  }
  return items;
}

export function createService(puter) {
  const folder = "daw-share";
  function requireSession() {
    if (!puter.authToken) throw new Error("Connect to Puter first.");
  }
  return {
    async ensureFolder() {
      requireSession();
      try { await puter.fs.stat(folder); }
      catch {
        try { await puter.fs.mkdir(folder, { dedupeName: false }); }
        catch (error) {
          // Another plugin instance may have created it concurrently.
          try { await puter.fs.stat(folder); } catch { throw error; }
        }
      }
    },
    async listMine() {
      requireSession();
      return (await puter.fs.readdir(folder)).map((file) => ({
        ...file, path: file.path || `${folder}/${file.name}`, isDir: file.is_dir,
      }));
    },
    async listShared() {
      requireSession();
      if (typeof puter.fs.listShared !== "function") throw new Error("This Puter deployment does not support shared-file listing.");
      const items = [];
      let cursor;
      do {
        const page = await puter.fs.listShared({ limit: 50, cursor });
        items.push(...page.items);
        cursor = page.cursor;
      } while (cursor);
      return items;
    },
    async upload(files) {
      requireSession();
      // One file per request makes a failed transfer easy to retry without overwrites.
      const results = [];
      for (const file of validateFiles(files)) {
        results.push(await puter.fs.upload([file], folder, { overwrite: false, dedupeName: true }));
      }
      return results;
    },
    async share(path, recipient) {
      requireSession();
      const value = recipient.trim();
      if (!value) throw new Error("Enter a collaborator's Puter username or email.");
      if (typeof puter.fs.share !== "function") throw new Error("This Puter deployment does not support filesystem sharing.");
      return puter.fs.share(path, value.includes("@") ? { email: value } : { username: value }, "read");
    },
    async read(path) {
      requireSession();
      const metadata = await puter.fs.stat(path);
      if (metadata.size > MAX_BYTES) throw new Error("File exceeds the 64 MiB scaffold limit.");
      const blob = await puter.fs.read(path);
      if (blob.size > MAX_BYTES) throw new Error("File exceeds the 64 MiB scaffold limit.");
      return blob;
    },
  };
}
