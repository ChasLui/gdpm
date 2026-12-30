(function (globalScope) {
  const DEFAULT_NAMESPACE = "gdpm-playground-v1";
  const META_FILENAME = ".gdpm_opfs_meta.json";

  function fnv1a32(bytes) {
    let hash = 0x811c9dc5;
    for (let idx = 0; idx < bytes.length; idx += 1) {
      hash ^= bytes[idx];
      hash = Math.imul(hash, 0x01000193) >>> 0;
    }
    return hash.toString(16).padStart(8, "0");
  }

  function joinPosix(base, name) {
    if (base === "/") return "/" + name;
    return base + "/" + name;
  }

  function getBaseFs(fsApi) {
    if (fsApi.filesystems && fsApi.filesystems.MEMFS) {
      return fsApi.filesystems.MEMFS;
    }
    if (fsApi.root && fsApi.root.mount && fsApi.root.mount.type) {
      return fsApi.root.mount.type;
    }
    throw new Error("Could not resolve base Emscripten MEMFS driver");
  }

  function isSymlinkMode(fsApi, mode) {
    return typeof fsApi.isLink === "function" ? fsApi.isLink(mode) : (mode & 0o170000) === 0o120000;
  }

  function statNoFollow(fsApi, targetPath) {
    if (typeof fsApi.lstat === "function") {
      return fsApi.lstat(targetPath);
    }
    return fsApi.stat(targetPath);
  }

  function createOpfsVfs(fsApi, options) {
    const opts = options || {};
    const namespace = opts.namespace || DEFAULT_NAMESPACE;
    const storageApi = Object.prototype.hasOwnProperty.call(opts, "storageApi")
      ? opts.storageApi
      : (globalScope.navigator && globalScope.navigator.storage ? globalScope.navigator.storage : null);
    const baseFs = getBaseFs(fsApi);

    let activeBackend = "memfs";
    let opfsSupported = false;
    let opfsMode = "none";
    let fallbackReason = "";
    let namespaceHandle = null;
    let mounts = [];
    let syncChain = Promise.resolve();
    let lastSyncMs = 0;
    let lastSyncDelta = { written: 0, updated: 0, deleted: 0 };
    let hydratedFromOpfs = false;

    function enqueue(task) {
      const next = syncChain.then(task, task);
      syncChain = next.catch(() => {});
      return next;
    }

    async function ensureDirHandle(rootHandle, relPath, create) {
      let current = rootHandle;
      const parts = relPath.split("/").filter(Boolean);
      for (const part of parts) {
        current = await current.getDirectoryHandle(part, { create: Boolean(create) });
      }
      return current;
    }

    async function readOpfsFileBytes(dirHandle, relPath) {
      const parts = relPath.split("/").filter(Boolean);
      const fileName = parts.pop();
      const parent = await ensureDirHandle(dirHandle, parts.join("/"), false);
      const fileHandle = await parent.getFileHandle(fileName, { create: false });
      const file = await fileHandle.getFile();
      const buffer = await file.arrayBuffer();
      return new Uint8Array(buffer);
    }

    async function writeOpfsFileBytes(dirHandle, relPath, bytes) {
      const parts = relPath.split("/").filter(Boolean);
      const fileName = parts.pop();
      const parent = await ensureDirHandle(dirHandle, parts.join("/"), true);
      const fileHandle = await parent.getFileHandle(fileName, { create: true });

      if (opfsMode === "opfs-sync-handle" && typeof fileHandle.createSyncAccessHandle === "function") {
        const handle = await fileHandle.createSyncAccessHandle();
        try {
          handle.truncate(0);
          handle.write(bytes, { at: 0 });
          handle.flush();
        } finally {
          handle.close();
        }
        return;
      }

      if (typeof fileHandle.createWritable === "function") {
        const writable = await fileHandle.createWritable();
        let writeOk = false;
        try {
          await writable.write(bytes);
          writeOk = true;
        } catch (error) {
          if (typeof writable.abort === "function") {
            try {
              await writable.abort();
            } catch {
            }
          }
          throw error;
        }
        if (writeOk) {
          await writable.close();
        }
        return;
      }

      throw new Error("OPFS file handle exposes neither createSyncAccessHandle nor createWritable");
    }

    async function removeOpfsEntry(dirHandle, relPath) {
      const parts = relPath.split("/").filter(Boolean);
      const targetName = parts.pop();
      if (!targetName) return;
      try {
        const parent = await ensureDirHandle(dirHandle, parts.join("/"), false);
        await parent.removeEntry(targetName, { recursive: true });
      } catch (error) {
        if (!error || error.name !== "NotFoundError") {
          throw error;
        }
      }
    }

    async function collectOpfsFilePaths(dirHandle, relPrefix, outSet) {
      for await (const [name, entry] of dirHandle.entries()) {
        if (name === META_FILENAME) continue;
        const relPath = relPrefix ? relPrefix + "/" + name : name;
        if (entry.kind === "directory") {
          await collectOpfsFilePaths(entry, relPath, outSet);
        } else {
          outSet.add(relPath);
        }
      }
    }

    async function pruneEmptyOpfsDirs(dirHandle, isRoot) {
      const names = [];
      for await (const [name, entry] of dirHandle.entries()) {
        if (entry.kind === "directory") {
          const empty = await pruneEmptyOpfsDirs(entry, false);
          if (empty) names.push(name);
        }
      }
      for (const name of names) {
        try {
          await dirHandle.removeEntry(name, { recursive: true });
        } catch {
        }
      }
      if (isRoot) return false;
      let count = 0;
      for await (const _entry of dirHandle.entries()) {
        count += 1;
        break;
      }
      return count === 0;
    }

    async function readMetaMap(dirHandle) {
      try {
        const raw = await readOpfsFileBytes(dirHandle, META_FILENAME);
        const parsed = JSON.parse(new TextDecoder("utf-8").decode(raw));
        return parsed && typeof parsed.modes === "object" ? parsed.modes : {};
      } catch {
        return {};
      }
    }

    async function writeMetaMap(dirHandle, modes) {
      const sorted = {};
      for (const key of Object.keys(modes).sort()) {
        sorted[key] = modes[key];
      }
      const payload = new TextEncoder().encode(JSON.stringify({ version: 1, modes: sorted }));
      await writeOpfsFileBytes(dirHandle, META_FILENAME, payload);
    }

    function collectVfsFiles(rootPath) {
      const results = new Map();
      const walk = (dirPath) => {
        let entries = [];
        try {
          entries = fsApi.readdir(dirPath);
        } catch {
          return;
        }
        for (const name of entries) {
          if (name === "." || name === "..") continue;
          const fullPath = joinPosix(dirPath, name);
          let stat;
          try {
            stat = statNoFollow(fsApi, fullPath);
          } catch {
            continue;
          }
          if (isSymlinkMode(fsApi, stat.mode)) {
            continue;
          }
          if (fsApi.isDir(stat.mode)) {
            walk(fullPath);
          } else {
            const bytes = fsApi.readFile(fullPath);
            const rel = fullPath.slice(rootPath.length + 1);
            results.set(rel, {
              bytes,
              size: bytes.length,
              mode: stat.mode & 0o777,
              hash: fnv1a32(bytes),
            });
          }
        }
      };
      walk(rootPath);
      return results;
    }

    function clearVfsChildren(dirPath) {
      let entries = [];
      try {
        entries = fsApi.readdir(dirPath);
      } catch {
        return;
      }
      for (const name of entries) {
        if (name === "." || name === "..") continue;
        const fullPath = joinPosix(dirPath, name);
        let stat;
        try {
          stat = statNoFollow(fsApi, fullPath);
        } catch {
          continue;
        }
        if (isSymlinkMode(fsApi, stat.mode)) {
          fsApi.unlink(fullPath);
        } else if (fsApi.isDir(stat.mode)) {
          clearVfsChildren(fullPath);
          fsApi.rmdir(fullPath);
        } else {
          fsApi.unlink(fullPath);
        }
      }
    }

    async function collectOpfsStats(dirHandle) {
      let files = 0;
      let bytes = 0;
      const walk = async (handle) => {
        for await (const [name, entry] of handle.entries()) {
          if (name === META_FILENAME) continue;
          if (entry.kind === "directory") {
            await walk(entry);
          } else {
            const file = await entry.getFile();
            files += 1;
            bytes += file.size;
          }
        }
      };
      await walk(dirHandle);
      return { files, bytes };
    }

    async function populateFromOpfs(mount) {
      if (!namespaceHandle || activeBackend === "memfs") return;
      const key = mount.opts.key;
      const dirHandle = await ensureDirHandle(namespaceHandle, key, true);
      const modes = await readMetaMap(dirHandle);
      clearVfsChildren(mount.mountpoint);
      mount.opfsMeta.synced.clear();

      let restored = 0;
      const walk = async (handle, relPrefix) => {
        for await (const [name, entry] of handle.entries()) {
          if (name === META_FILENAME) continue;
          const relPath = relPrefix ? relPrefix + "/" + name : name;
          const fullVfsPath = joinPosix(mount.mountpoint, relPath);
          if (entry.kind === "directory") {
            fsApi.mkdirTree(fullVfsPath);
            await walk(entry, relPath);
          } else {
            const file = await entry.getFile();
            const bytes = new Uint8Array(await file.arrayBuffer());
            const slash = fullVfsPath.lastIndexOf("/");
            if (slash > 0) {
              fsApi.mkdirTree(fullVfsPath.slice(0, slash));
            }
            fsApi.writeFile(fullVfsPath, bytes);
            const restoredMode = typeof modes[relPath] === "number" ? modes[relPath] : 0o644;
            fsApi.chmod(fullVfsPath, restoredMode);
            mount.opfsMeta.synced.set(relPath, {
              size: bytes.length,
              mode: restoredMode,
              hash: fnv1a32(bytes),
            });
            restored += 1;
          }
        }
      };
      await walk(dirHandle, "");
      if (typeof mount.opts.rootMode === "number") {
        fsApi.chmod(mount.mountpoint, mount.opts.rootMode);
      }
      if (restored > 0) {
        hydratedFromOpfs = true;
      }
    }

    async function persistToOpfs(mount) {
      if (!namespaceHandle || activeBackend === "memfs") return;
      const started = performance.now();
      const key = mount.opts.key;
      const dirHandle = await ensureDirHandle(namespaceHandle, key, true);
      const currentFiles = collectVfsFiles(mount.mountpoint);
      const synced = mount.opfsMeta.synced;
      const modes = {};
      let written = 0;
      let updated = 0;
      let deleted = 0;

      for (const [relPath, entry] of currentFiles.entries()) {
        modes[relPath] = entry.mode;
        const prev = synced.get(relPath);
        if (!prev) {
          await writeOpfsFileBytes(dirHandle, relPath, entry.bytes);
          synced.set(relPath, { size: entry.size, mode: entry.mode, hash: entry.hash });
          written += 1;
        } else if (prev.hash !== entry.hash || prev.size !== entry.size || prev.mode !== entry.mode) {
          if (prev.hash !== entry.hash || prev.size !== entry.size) {
            await writeOpfsFileBytes(dirHandle, relPath, entry.bytes);
          }
          synced.set(relPath, { size: entry.size, mode: entry.mode, hash: entry.hash });
          updated += 1;
        }
      }

      const removedPaths = new Set();
      for (const prevPath of synced.keys()) {
        if (!currentFiles.has(prevPath)) {
          removedPaths.add(prevPath);
        }
      }
      const existingOpfsFiles = new Set();
      await collectOpfsFilePaths(dirHandle, "", existingOpfsFiles);
      for (const opfsPath of existingOpfsFiles) {
        if (!currentFiles.has(opfsPath)) {
          removedPaths.add(opfsPath);
        }
      }
      for (const relPath of removedPaths) {
        await removeOpfsEntry(dirHandle, relPath);
        synced.delete(relPath);
        deleted += 1;
      }

      if (deleted > 0) {
        await pruneEmptyOpfsDirs(dirHandle, true);
      }

      if (written > 0 || updated > 0 || deleted > 0) {
        await writeMetaMap(dirHandle, modes);
      }

      const elapsed = Math.max(0, performance.now() - started);
      lastSyncMs = Math.round((lastSyncMs + elapsed) * 100) / 100;
      lastSyncDelta = {
        written: lastSyncDelta.written + written,
        updated: lastSyncDelta.updated + updated,
        deleted: lastSyncDelta.deleted + deleted,
      };
    }

    const fsType = {
      mount(mount) {
        const rootNode = baseFs.mount(mount);
        mount.opfsMeta = {
          key: mount.opts.key,
          synced: new Map(),
        };
        return rootNode;
      },
      syncfs(mount, populate, callback) {
        enqueue(async () => {
          if (populate) {
            await populateFromOpfs(mount);
          } else {
            await persistToOpfs(mount);
          }
        }).then(
          () => callback(null),
          (error) => callback(error)
        );
      },
    };

    async function probeBackend() {
      if (!storageApi || typeof storageApi.getDirectory !== "function") {
        opfsSupported = false;
        opfsMode = "none";
        fallbackReason = "OPFS navigator.storage.getDirectory() unavailable";
        return;
      }
      try {
        const root = await storageApi.getDirectory();
        const nsHandle = await root.getDirectoryHandle(namespace, { create: true });
        const probeHandle = await nsHandle.getFileHandle(".gdpm_opfs_probe", { create: true });
        if (typeof probeHandle.createSyncAccessHandle === "function") {
          const syncHandle = await probeHandle.createSyncAccessHandle();
          try {
            syncHandle.flush();
          } finally {
            syncHandle.close();
          }
          opfsMode = "opfs-sync-handle";
        } else if (typeof probeHandle.createWritable === "function") {
          const writable = await probeHandle.createWritable();
          await writable.close();
          opfsMode = "opfs-writable";
        } else {
          opfsSupported = false;
          opfsMode = "none";
          fallbackReason = "OPFS FileSystemFileHandle lacks sync and writable APIs";
          return;
        }
        try {
          await nsHandle.removeEntry(".gdpm_opfs_probe");
        } catch {
        }
        namespaceHandle = nsHandle;
        opfsSupported = true;
        fallbackReason = "";
      } catch (error) {
        opfsSupported = false;
        opfsMode = "none";
        namespaceHandle = null;
        fallbackReason = error && error.message ? error.message : String(error);
      }
    }

    async function init(preferredMode) {
      await probeBackend();
      if (preferredMode === "memfs" || !opfsSupported) {
        activeBackend = "memfs";
      } else {
        activeBackend = opfsMode;
      }
      return activeBackend;
    }

    function ensureMountDir(mountpath) {
      try {
        fsApi.stat(mountpath);
      } catch {
        fsApi.mkdirTree(mountpath);
      }
    }

    function mountPoint(mountpath, key, rootMode) {
      ensureMountDir(mountpath);
      const driver = activeBackend === "memfs" ? baseFs : fsType;
      const mounted = fsApi.mount(driver, { key, rootMode }, mountpath);
      const mountObj = mounted && mounted.opts ? mounted : (mounted && mounted.mount ? mounted.mount : mounted);
      if (typeof rootMode === "number") {
        fsApi.chmod(mountpath, rootMode);
      }
      const existing = mounts.find((item) => item.mountpath === mountpath);
      if (existing) {
        existing.mount = mountObj;
        existing.key = key;
        existing.rootMode = rootMode;
        existing.driver = activeBackend;
      } else {
        mounts.push({ mountpath, key, rootMode, driver: activeBackend, mount: mountObj });
      }
      return mounted;
    }

    function syncAll(populate) {
      if (activeBackend === "memfs") {
        return Promise.resolve();
      }
      if (!populate) {
        lastSyncDelta = { written: 0, updated: 0, deleted: 0 };
        lastSyncMs = 0;
      }
      return new Promise((resolve, reject) => {
        fsApi.syncfs(Boolean(populate), (error) => {
          if (error) reject(error);
          else resolve();
        });
      });
    }

    function wipeOpfs() {
      return enqueue(async () => {
        if (!storageApi || typeof storageApi.getDirectory !== "function") {
          return;
        }
        const root = await storageApi.getDirectory();
        try {
          await root.removeEntry(namespace, { recursive: true });
        } catch (error) {
          if (!error || error.name !== "NotFoundError") {
            throw error;
          }
        }
        namespaceHandle = await root.getDirectoryHandle(namespace, { create: true });
        for (const item of mounts) {
          if (item.mount && item.mount.opfsMeta && item.mount.opfsMeta.synced) {
            item.mount.opfsMeta.synced.clear();
          }
        }
        hydratedFromOpfs = false;
        lastSyncDelta = { written: 0, updated: 0, deleted: 0 };
        lastSyncMs = 0;
      });
    }

    function setBackend(mode) {
      return enqueue(async () => {
        if (mode === "opfs" && !opfsSupported) {
          return activeBackend;
        }
        const nextBackend = mode === "memfs" ? "memfs" : opfsMode;
        if (nextBackend === activeBackend) {
          return activeBackend;
        }
        const snapshots = mounts.map((item) => ({
          mountpath: item.mountpath,
          key: item.key,
          rootMode: item.rootMode,
          files: collectVfsFiles(item.mountpath),
        }));
        for (const item of mounts) {
          try {
            fsApi.unmount(item.mountpath);
          } catch {
          }
        }
        activeBackend = nextBackend;
        mounts = [];
        for (const snap of snapshots) {
          mountPoint(snap.mountpath, snap.key, snap.rootMode);
          for (const [relPath, entry] of snap.files.entries()) {
            const fullPath = joinPosix(snap.mountpath, relPath);
            const slash = fullPath.lastIndexOf("/");
            if (slash > 0) fsApi.mkdirTree(fullPath.slice(0, slash));
            fsApi.writeFile(fullPath, entry.bytes);
            fsApi.chmod(fullPath, entry.mode);
          }
          if (typeof snap.rootMode === "number") {
            fsApi.chmod(snap.mountpath, snap.rootMode);
          }
        }
        if (activeBackend !== "memfs") {
          lastSyncDelta = { written: 0, updated: 0, deleted: 0 };
          lastSyncMs = 0;
          for (const item of mounts) {
            await persistToOpfs(item.mount);
          }
        }
        return activeBackend;
      });
    }

    async function getStats() {
      let opfsFiles = 0;
      let opfsBytes = 0;
      if (namespaceHandle && activeBackend !== "memfs") {
        for (const item of mounts) {
          try {
            const sub = await ensureDirHandle(namespaceHandle, item.key, false);
            const subStats = await collectOpfsStats(sub);
            opfsFiles += subStats.files;
            opfsBytes += subStats.bytes;
          } catch {
          }
        }
      }
      let quotaUsage = null;
      let quotaTotal = null;
      if (storageApi && typeof storageApi.estimate === "function") {
        try {
          const est = await storageApi.estimate();
          if (typeof est.usage === "number") quotaUsage = est.usage;
          if (typeof est.quota === "number") quotaTotal = est.quota;
        } catch {
        }
      }
      return {
        backend: activeBackend,
        opfsSupported,
        namespace,
        fallbackReason,
        mounts: mounts.map((item) => ({
          mountpath: item.mountpath,
          key: item.key,
          mode: "0" + (item.rootMode || 0o755).toString(8),
          driver: activeBackend,
        })).concat([{
          mountpath: "/registry",
          key: "registry",
          mode: "0755",
          driver: "memfs",
        }]),
        opfsFiles,
        opfsBytes,
        quotaUsage,
        quotaTotal,
        lastSyncMs,
        lastSyncDelta,
        hydratedFromOpfs,
      };
    }

    return {
      init,
      mountPoint,
      syncAll,
      wipeOpfs,
      setBackend,
      getStats,
      clearVfsChildren,
      fsType,
    };
  }

  if (typeof module !== "undefined" && module.exports) {
    module.exports = { createOpfsVfs, fnv1a32 };
  }
  globalScope.createOpfsVfs = createOpfsVfs;
})(typeof self !== "undefined" ? self : globalThis);
