(function () {
  var DB_NAME = 'perlin-web';
  var STATE_STORE = 'state';
  var FILE_STORE = 'files';
  var DATA_DIR = '/perlin';
  var SAMPLES_REPO = DATA_DIR + '/bedrock-samples/repo';
  var MOJANG_MANIFEST = 'https://piston-meta.mojang.com/mc/game/version_manifest_v2.json';
  var PROGRAMMER_ART = DATA_DIR + '/texturepacks/perlin-programmer-art.zip';
  var SKIP_PERSIST = {
    'bedrock-samples': 1, server_packs_extracted: 1, screenshots: 1, ui_generated: 1,
    ui_defaults: 1, animation_overrides: 1, 'perlin.log': 1, 'blocks.log': 1
  };
  var CONCURRENCY = 64;
  var CDN_BASE = 'https://cdn.jsdelivr.net/gh/';

  var el = function (id) { return document.getElementById(id); };
  // Cancel only the browser menu, not right-button input or clicks elsewhere.
  document.addEventListener('contextmenu', function (event) {
    var canvas = el('canvas');
    if (canvas && (event.target === canvas || document.pointerLockElement === canvas))
      event.preventDefault();
  }, true);
  var statusEl = el('status');
  var barEl = el('bar');
  var progressEl = el('progress');
  var bootEl = el('boot');
  var runtimeReady = false;
  var starting = false;
  var lastSaved = {};

  // Movements as the mouse sends them. Without this the system accelerates them, and a mouse with a high
  // polling rate can make the view jump. Some browsers and systems refuse it, then the usual lock has to do.
  function lockRawMouse(canvas) {
    var request = canvas.requestPointerLock;
    if (!request) return;
    var raw = true;
    function usual() {
      var lock = request.call(canvas);
      if (lock && lock.catch) lock.catch(function () {});
      return lock;
    }
    canvas.requestPointerLock = function () {
      if (!raw) return usual();
      var lock;
      try { lock = request.call(canvas, { unadjustedMovement: true }); }
      catch (e) { raw = false; return usual(); }
      if (!lock || !lock.catch) return lock;
      return lock.catch(function (error) {
        // Refused for now, for example right after Escape: the next click asks again.
        if (error && error.name !== 'NotSupportedError') return;
        raw = false;
        return usual();
      });
    };
  }
  lockRawMouse(el('canvas'));

  // The browser takes Escape for itself while the mouse is locked: it frees the mouse and tells the page
  // nothing about the key. Hand the key to the game when the mouse was freed without being asked to.
  (function () {
    var askedFor = false, escapeAt = -Infinity;
    var exit = document.exitPointerLock;
    if (!exit) return;
    document.exitPointerLock = function () {
      askedFor = true;
      return exit.call(document);
    };
    window.addEventListener('keydown', function (event) {
      if (event.code === 'Escape') escapeAt = performance.now();
    }, true);
    document.addEventListener('pointerlockchange', function () {
      var wasAskedFor = askedFor;
      askedFor = false;
      if (document.pointerLockElement || wasAskedFor) return;
      setTimeout(function () {
        // Another tab or window frees the mouse too, and some browsers do pass the key on.
        if (document.hidden || !document.hasFocus() || performance.now() - escapeAt < 250) return;
        ['keydown', 'keyup'].forEach(function (type) {
          window.dispatchEvent(new KeyboardEvent(type, {
            code: 'Escape', key: 'Escape', keyCode: 27, bubbles: true, cancelable: true
          }));
        });
      }, 30);
    });
  })();

  function setStatus(text, isError) {
    statusEl.textContent = text;
    statusEl.className = isError ? 'error' : '';
  }

  function setProgress(fraction) {
    progressEl.hidden = fraction < 0;
    if (fraction >= 0) barEl.style.width = Math.max(0, Math.min(1, fraction)) * 100 + '%';
  }

  function openDb() {
    return new Promise(function (resolve, reject) {
      var request = indexedDB.open(DB_NAME, 1);
      request.onupgradeneeded = function () {
        var db = request.result;
        if (!db.objectStoreNames.contains(STATE_STORE)) db.createObjectStore(STATE_STORE);
        if (!db.objectStoreNames.contains(FILE_STORE)) db.createObjectStore(FILE_STORE);
      };
      request.onsuccess = function () { resolve(request.result); };
      request.onerror = function () { reject(request.error); };
    });
  }

  function transactionDone(tx) {
    return new Promise(function (resolve, reject) {
      tx.oncomplete = function () { resolve(); };
      tx.onerror = function () { reject(tx.error); };
      tx.onabort = function () { reject(tx.error); };
    });
  }

  function cursorAll(db, storeName, visit) {
    return new Promise(function (resolve, reject) {
      var request = db.transaction(storeName, 'readonly').objectStore(storeName).openCursor();
      request.onsuccess = function () {
        var cursor = request.result;
        if (!cursor) { resolve(); return; }
        visit(cursor.key, cursor.value);
        cursor.continue();
      };
      request.onerror = function () { reject(request.error); };
    });
  }

  function isDirectory(mode) { return (mode & 61440) === 16384; }

  var knownDirs = {};
  function ensureDir(path) {
    if (knownDirs[path]) return;
    try { Module.FS.mkdirTree(path); } catch (e) {}
    knownDirs[path] = 1;
  }

  function writeFile(path, bytes) {
    var slash = path.lastIndexOf('/');
    if (slash > 0) ensureDir(path.substring(0, slash));
    Module.FS.writeFile(path, bytes);
  }

  function fileStamp(stat) { return stat.size + ':' + (+stat.mtime); }

  async function restoreState(db) {
    await cursorAll(db, STATE_STORE, function (key, value) {
      var path = DATA_DIR + '/' + key;
      try {
        writeFile(path, new Uint8Array(value.bytes));
        lastSaved[key] = fileStamp(Module.FS.stat(path));
      } catch (e) {}
    });
  }

  // Stamps have whole seconds: the engine could change a file in the second in which it was restored.
  function distrustFreshStamps() {
    var second = ':' + Math.floor(Date.now() / 1000);
    Object.keys(lastSaved).forEach(function (rel) {
      if (lastSaved[rel].endsWith(second)) lastSaved[rel] = '';
    });
  }

  function walk(dir, relative, out) {
    var names;
    try { names = Module.FS.readdir(dir); } catch (e) { return; }
    names.forEach(function (name) {
      if (name === '.' || name === '..') return;
      if (!relative && SKIP_PERSIST[name]) return;
      if (name === 'client.jar' || name === 'client.jar.part') return;
      var full = dir + '/' + name;
      var rel = relative ? relative + '/' + name : name;
      var stat;
      try { stat = Module.FS.stat(full); } catch (e) { return; }
      if (isDirectory(stat.mode)) walk(full, rel, out);
      else out.push({ rel: rel, full: full, stamp: fileStamp(stat) });
    });
  }

  // Keep deleted cache files and the cleanup journal deleted in IndexedDB too.
  // Never propagate unrelated filesystem absences (worlds, accounts, mods, etc.).
  function cleanupManaged(rel) {
    return rel === 'storage-cleanup.pending' || /^(server_packs|server_packs_extracted|shaderpacks|cache|featured)\//.test(rel);
  }
  function missingFile(rel) {
    try { Module.FS.stat(DATA_DIR + '/' + rel); return false; }
    catch (e) { return e && e.errno === 44; } // Emscripten ENOENT, not permission/IO errors
  }
  var saving = false, saveAgain = false;
  async function saveState() {
    if (!runtimeReady) return;
    if (saving) { saveAgain = true; return; }
    saving = true;
    var db;
    try {
      var files = [];
      walk(DATA_DIR, '', files);
      var changed = files.filter(function (f) { return lastSaved[f.rel] !== f.stamp; });
      var deleted = Object.keys(lastSaved).filter(function (rel) { return cleanupManaged(rel) && missingFile(rel); });
      if (!changed.length && !deleted.length) return;
      db = await openDb();
      var tx = db.transaction(STATE_STORE, 'readwrite');
      var store = tx.objectStore(STATE_STORE);
      var written = [];
      changed.forEach(function (f) {
        try {
          var bytes = Module.FS.readFile(f.full);
          store.put({ bytes: bytes.buffer, stamp: f.stamp }, f.rel);
          written.push(f);
        } catch (e) {}
      });
      deleted.forEach(function (rel) { store.delete(rel); });
      await transactionDone(tx);
      // Update tracking only after the transaction commits.
      written.forEach(function (f) { lastSaved[f.rel] = f.stamp; });
      deleted.forEach(function (rel) { delete lastSaved[rel]; });
    } catch (e) {
      console.warn('Perlin state save failed: ' + e);
    } finally {
      if (db) db.close();
      saving = false;
      if (saveAgain) { saveAgain = false; saveState(); }
    }
  }

  function rawUrl(manifest, path) {
    if (manifest.baseUrl) return manifest.baseUrl + path.split('/').map(encodeURIComponent).join('/');
    return 'https://raw.githubusercontent.com/' + manifest.repository + '/' + manifest.ref + '/' +
      path.split('/').map(encodeURIComponent).join('/');
  }

  function cdnUrl(manifest, path) {
    return CDN_BASE + manifest.repository + '@' + manifest.ref + '/' + path.split('/').map(encodeURIComponent).join('/');
  }

  async function fetchWithRetry(url, fallbackUrl) {
    var lastError;
    for (var attempt = 0; attempt < 4; attempt++) {
      try {
        var response = await fetch(attempt % 2 === 0 || !fallbackUrl ? url : fallbackUrl, { mode: 'cors', credentials: 'omit' });
        if (!response.ok) throw new Error('HTTP ' + response.status);
        return new Uint8Array(await response.arrayBuffer());
      } catch (e) {
        lastError = e;
        await new Promise(function (r) { setTimeout(r, 400 * (attempt + 1)); });
      }
    }
    throw lastError;
  }

  var persistence = Promise.resolve();
  var firstFrame = null;

  async function ensureSamples(db, includeSounds) {
    setStatus('Reading asset list...');
    var manifestResponse = await fetch('assets-manifest.json', { cache: 'no-cache' });
    if (!manifestResponse.ok) throw new Error('assets-manifest.json is missing (HTTP ' + manifestResponse.status + ')');
    var manifest = await manifestResponse.json();
    var wanted = manifest.files.core.slice();
    if (includeSounds) wanted = wanted.concat(manifest.files.sounds);
    var wantedSet = {};
    wanted.forEach(function (p) { wantedSet[p] = 1; });

    var cached = {};
    setStatus('Loading cached assets...');
    await cursorAll(db, FILE_STORE, function (key, value) {
      if (value.ref !== manifest.ref) return;
      if (wantedSet[key]) writeFile(SAMPLES_REPO + '/' + key, new Uint8Array(value.bytes));
      cached[key] = 1;
    });

    var missing = wanted.filter(function (p) { return !cached[p]; });
    if (missing.length) {
      var total = missing.length;
      var done = 0;
      var failed = [];
      var pending = [];
      var flushing = Promise.resolve();
      function flush(batch) {
        flushing = flushing.then(async function () {
          var tx = db.transaction(FILE_STORE, 'readwrite');
          var store = tx.objectStore(FILE_STORE);
          batch.forEach(function (item) { store.put({ bytes: item.bytes.buffer, ref: manifest.ref }, item.path); });
          await transactionDone(tx);
        }).catch(function () {});
      }
      var next = 0;
      async function worker() {
        while (next < missing.length) {
          var path = missing[next++];
          try {
            var bytes = await fetchWithRetry(cdnUrl(manifest, path), rawUrl(manifest, path));
            writeFile(SAMPLES_REPO + '/' + path, bytes);
            pending.push({ path: path, bytes: bytes });
            if (pending.length >= 200) { flush(pending); pending = []; }
          } catch (e) {
            failed.push(path);
          }
          done++;
          if (done % 8 === 0 || done === total) {
            setProgress(done / total);
            setStatus('Downloading assets from GitHub: ' + done + ' / ' + total);
          }
        }
      }
      var workers = [];
      for (var i = 0; i < CONCURRENCY; i++) workers.push(worker());
      await Promise.all(workers);
      if (pending.length) flush(pending);
      persistence = flushing;
      if (failed.length) {
        var coreFailed = failed.filter(function (p) { return manifest.files.core.indexOf(p) >= 0; });
        if (coreFailed.length) throw new Error(coreFailed.length + ' required files failed to download (first: ' + coreFailed[0] + '). Reload the page to retry.');
      }
    }
    writeFile(DATA_DIR + '/bedrock-samples/.ready3', new Uint8Array(0));
    setProgress(-1);
    return { manifest: manifest, cached: cached };
  }

  function hasFile(path) {
    try { Module.FS.stat(path); return true; } catch (e) { return false; }
  }

  async function fetchJson(url) {
    var response = await fetch(url, { mode: 'cors', credentials: 'omit' });
    if (!response.ok) throw new Error('HTTP ' + response.status);
    return response.json();
  }

  function programmerArtReady() {
    try {
      var size = Module.FS.stat(PROGRAMMER_ART).size;
      if (size < 22 || size > 64 * 1048576) return false;
      var file = Module.FS.open(PROGRAMMER_ART, 'r');
      var signature = new Uint8Array(4);
      try {
        return Module.FS.read(file, signature, 0, 4, 0) === 4 &&
          signature[0] === 80 && signature[1] === 75 && signature[2] === 3 && signature[3] === 4;
      } finally { Module.FS.close(file); }
    } catch (e) { return false; }
  }

  async function ensureProgrammerArt(version) {
    if (programmerArtReady()) return;
    var indexUrl = version.assetIndex && version.assetIndex.url;
    if (!indexUrl) throw new Error('Mojang asset index is missing');
    var index = await fetchJson(indexUrl);
    var objects = index.objects || {};
    var asset = objects['minecraft/resourcepacks/programmer_art.zip'] || objects['minecraft/resourcepacks/programer_art.zip'];
    if (!asset || !/^[0-9a-f]{40}$/.test(asset.hash) || !Number.isSafeInteger(asset.size) ||
        asset.size < 22 || asset.size > 64 * 1048576) throw new Error('Invalid Programmer Art asset metadata');
    var response = await fetch('https://resources.download.minecraft.net/' + asset.hash.slice(0, 2) + '/' + asset.hash,
        { mode: 'cors', credentials: 'omit' });
    if (!response.ok) throw new Error('Programmer Art download failed (HTTP ' + response.status + ')');
    var bytes = new Uint8Array(await response.arrayBuffer());
    if (bytes.length !== asset.size || bytes[0] !== 80 || bytes[1] !== 75 || bytes[2] !== 3 || bytes[3] !== 4)
      throw new Error('Programmer Art is not the expected archive');
    var digest = new Uint8Array(await crypto.subtle.digest('SHA-1', bytes));
    var hash = Array.from(digest, function (b) { return b.toString(16).padStart(2, '0'); }).join('');
    if (hash !== asset.hash) throw new Error('Programmer Art checksum mismatch');
    writeFile(PROGRAMMER_ART, bytes);
  }

  async function ensureClientAssets() {
    var baseReady = hasFile(DATA_DIR + '/assets/.ready16') && hasFile(DATA_DIR + '/assets/weather_rain.png') &&
        hasFile(DATA_DIR + '/assets/weather_snow.png') && hasFile(DATA_DIR + '/fonts/unifont.hex') &&
        hasFile(DATA_DIR + '/font/ascii.png') && hasFile(DATA_DIR + '/font/accented.png');
    if (baseReady && programmerArtReady()) return;
    setStatus('Looking up the current Minecraft version...');
    var manifest = await fetchJson(MOJANG_MANIFEST);
    var entry = manifest.versions.filter(function (v) { return v.id === manifest.latest.release; })[0];
    if (!entry) throw new Error('Mojang version manifest has no release entry');
    var version = await fetchJson(entry.url);
    await ensureProgrammerArt(version).catch(function (e) { console.warn('Programmer Art unavailable: ' + e); });
    if (baseReady) return;
    var jarUrl = version.downloads && version.downloads.client && version.downloads.client.url;
    if (!jarUrl) throw new Error('Mojang version metadata has no client download');
    var response = await fetch(jarUrl, { mode: 'cors', credentials: 'omit' });
    if (!response.ok) throw new Error('client download failed (HTTP ' + response.status + ')');
    var total = +response.headers.get('content-length') || 0;
    var chunks = [];
    var received = 0;
    var reader = response.body.getReader();
    for (;;) {
      var part = await reader.read();
      if (part.done) break;
      chunks.push(part.value);
      received += part.value.length;
      setStatus('Downloading game data from Mojang: ' + Math.round(received / 1048576) + ' MB' + (total ? ' / ' + Math.round(total / 1048576) + ' MB' : ''));
    }
    var bytes = new Uint8Array(received);
    var at = 0;
    chunks.forEach(function (c) { bytes.set(c, at); at += c.length; });
    writeFile(DATA_DIR + '/fonts/client.jar', bytes);
  }

  async function fetchSoundsInBackground(db, samples) {
    try {
      var manifest = samples.manifest;
      var queue = manifest.files.sounds.filter(function (p) { return !samples.cached[p]; });
      var next = 0;
      var failed = 0;
      async function worker() {
        while (next < queue.length) {
          var path = queue[next++];
          try {
            var bytes = await fetchWithRetry(cdnUrl(manifest, path), rawUrl(manifest, path));
            var tx = db.transaction(FILE_STORE, 'readwrite');
            tx.objectStore(FILE_STORE).put({ bytes: bytes.buffer, ref: manifest.ref }, path);
            await transactionDone(tx);
          } catch (e) { failed++; }
        }
      }
      var workers = [];
      for (var i = 0; i < 8; i++) workers.push(worker());
      await Promise.all(workers);
      if (!failed) {
        var tx2 = db.transaction(STATE_STORE, 'readwrite');
        tx2.objectStore(STATE_STORE).put({ bytes: new Uint8Array([1]).buffer, stamp: 'sounds' }, '.sounds-cached');
        await transactionDone(tx2);
      }
    } catch (e) {}
  }

  async function soundsCached(db) {
    return new Promise(function (resolve) {
      var request = db.transaction(STATE_STORE, 'readonly').objectStore(STATE_STORE).get('.sounds-cached');
      request.onsuccess = function () { resolve(!!request.result); };
      request.onerror = function () { resolve(false); };
    });
  }

  function rendererPreference() {
    var saved = {};
    try { saved = JSON.parse(Module.FS.readFile(DATA_DIR + '/options.json', {encoding: 'utf8'})); } catch (e) {}
    if (!saved || typeof saved !== 'object') saved = {};
    var requested = new URL(location.href).searchParams.get('renderer');
    var override = requested === 'webgl' || requested === 'webgl2' || requested === 'gles' ? 'gles' :
                   requested === 'webgpu' ? 'webgpu' : '';
    Module.perlinRendererOverride = override;
    var choice = override || saved.renderer || 'auto';
    // An absent saved pack must not force a different renderer. Query the
    // actual linked compiler rather than assuming all web builds lack Tint.
    var pack = saved.shaderPack;
    var compiler = typeof Module['_perlin_web_has_tint'] === 'function' && Module['_perlin_web_has_tint']() !== 0;
    if (choice === 'auto' && !compiler && typeof pack === 'string' && pack && pack.toLowerCase() !== 'vibrant visuals') {
      var path = DATA_DIR + '/shaderpacks/' + pack;
      var installed = [path, path + '.zip'].some(function (name) {
        try { Module.FS.stat(name); return true; } catch (e) { return false; }
      });
      if (installed) return 'gles';
    }
    return choice;
  }

  function gpuTimeout(promise, ms) {
    var timer;
    return Promise.race([promise, new Promise(function (_, reject) {
      timer = setTimeout(function () { reject(new Error('WebGPU initialization timed out')); }, ms);
    })]).finally(function () { clearTimeout(timer); });
  }

  // Queue completions are native browser promises. Emscripten's C callback
  // delivery is not guaranteed to keep pace with the requestAnimationFrame
  // loop. Use the actual device queue as the frame-ring backpressure authority.
  //
  // Firefox only looks for finished work on a submission or ten times per second. A game that waits for
  // its queue submits nothing, so it would wait for that tenth. `late` keeps asking with empty submissions.
  function createWebGpuFrameGate(device, onError, late) {
    var submitted = 0, completed = 0, failed = false, asking = false;
    function ask() {
      asking = false;
      if (failed || completed >= submitted) return;
      try { device.queue.submit([]); } catch (e) { failure(e); return; }
      askSoon();
    }
    function askSoon() {
      if (!late || asking) return;
      asking = true;
      setTimeout(ask, 3);
    }
    function failure(error) {
      if (failed) return;
      failed = true;
      onError(error);
    }
    return {
      submit: function () {
        if (failed) return;
        var serial = ++submitted;
        try {
          if (serial === 1) console.info('[webgpu] first engine frame queued');
          device.queue.onSubmittedWorkDone().then(function () {
            if (completed === 0) console.info('[webgpu] first engine frame completed');
            completed = Math.max(completed, serial);
          }, failure);
          askSoon();
        } catch (e) { failure(e); }
      },
      ready: function (depth) { return !failed && submitted - completed < Math.max(1, depth); },
      stats: function () { return {submitted: submitted, completed: completed, failed: failed}; }
    };
  }

  async function acquireWebGpu() {
    Module.preinitializedWebGPUDevice = null;
    Module['perlinWebGpuGate'] = null;
    Module.perlinWebGpuLost = false;
    if (rendererPreference() === 'gles') {
      Module['perlinRendererOverride'] = 'gles';
      console.info('[web] WebGL selected (renderer preference or installed shader pack without Tint)');
      return false;
    }
    if (!navigator.gpu) {
      Module['perlinRendererOverride'] = 'gles';
      console.info('[web] WebGPU unavailable; using WebGL 2');
      return false;
    }
    var device = null;
    try {
      var adapter = await gpuTimeout(navigator.gpu.requestAdapter(), 5000);
      if (!adapter) throw new Error('no hardware adapter');
      var info = adapter.info || {};
      if (adapter.isFallbackAdapter || info.isFallbackAdapter ||
          /swiftshader|llvmpipe|software raster/i.test([info.vendor, info.device, info.description].join(' ')))
        throw new Error('software WebGPU adapter');
      var wanted = ['depth-clip-control', 'depth32float-stencil8', 'texture-compression-bc', 'indirect-first-instance',
                    'rg11b10ufloat-renderable', 'float32-filterable', 'float32-blendable', 'shader-f16'];
      var features = wanted.filter(function (f) { return adapter.features.has(f); });
      var limits = {};
      // Request real engine-relevant maxima, not arbitrary properties of the
      // WebIDL limits object (and not future, unknown feature names).
      ['maxTextureDimension2D', 'maxTextureArrayLayers', 'maxBufferSize', 'maxStorageBufferBindingSize',
       'maxUniformBufferBindingSize', 'maxBindingsPerBindGroup', 'maxSampledTexturesPerShaderStage',
       'maxSamplersPerShaderStage', 'maxStorageBuffersPerShaderStage', 'maxStorageTexturesPerShaderStage',
       'maxColorAttachments', 'maxColorAttachmentBytesPerSample', 'maxVertexAttributes',
       'maxVertexBuffers', 'maxComputeWorkgroupStorageSize', 'maxComputeInvocationsPerWorkgroup'].forEach(function (key) {
        if (Number.isFinite(adapter.limits[key])) limits[key] = adapter.limits[key];
      });
      var request = adapter.requestDevice({requiredFeatures: features, requiredLimits: limits});
      try { device = await gpuTimeout(request, 8000); }
      catch (e) { request.then(function (late) { late.destroy(); }, function () {}); throw e; }
      var canvas = document.createElement('canvas');
      canvas.width = canvas.height = 4;
      var context = canvas.getContext('webgpu');
      if (!context) throw new Error('WebGPU canvas unavailable');
      var format = navigator.gpu.getPreferredCanvasFormat();
      device.pushErrorScope('validation');
      try {
        context.configure({device: device, format: format, usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_SRC});
        var encoder = device.createCommandEncoder();
        var pass = encoder.beginRenderPass({colorAttachments: [{view: context.getCurrentTexture().createView(),
          loadOp: 'clear', storeOp: 'store', clearValue: {r: 0, g: 0, b: 0, a: 1}}]});
        pass.end();
        device.queue.submit([encoder.finish()]);
        var validation = await gpuTimeout(device.popErrorScope(), 5000);
        if (validation) throw new Error(validation.message);
        // The second of two answers shows how late they come; the first one may compile shaders.
        await gpuTimeout(device.queue.onSubmittedWorkDone(), 5000);
        device.queue.submit([device.createCommandEncoder().finish()]);
        var asked = performance.now();
        await gpuTimeout(device.queue.onSubmittedWorkDone(), 5000);
        var late = performance.now() - asked > 30;
        if (late) console.info('[webgpu] finished work is reported late; asking for it');
      } finally { context.unconfigure(); }
      Module.preinitializedWebGPUDevice = device;
      Module['perlinWebGpuGate'] = createWebGpuFrameGate(device, function (error) {
        if (Module.preinitializedWebGPUDevice === device)
          webGpuFailure('WebGPU queue completion failed: ' + String(error));
      }, late);
      Module.perlinWebGpuInfo = {vendor: info.vendor || '', name: info.description || info.device || info.architecture || 'Browser GPU', format: format};
      device.lost.then(function (lost) {
        if (Module.preinitializedWebGPUDevice !== device) return;
        if (lost.reason === 'destroyed') return;
        Module.perlinWebGpuLost = true;
        console.warn('[webgpu] device lost: ' + lost.reason + ': ' + lost.message);
        if (Module.perlinWebGpuUsed) webGpuFailure('WebGPU device lost: ' + lost.message);
      });
      var lastError = '', repeats = 0;
      device.addEventListener('uncapturederror', function (event) {
        if (Module.preinitializedWebGPUDevice !== device) return;
        if (Module.perlinJavaPackActive) Module.perlinJavaPackValidationFailed = true;
        var message = String(event.error && event.error.message || 'unknown GPU error');
        repeats = message === lastError ? repeats + 1 : 1;
        lastError = message;
        if (repeats === 1 || repeats === 8 || repeats % 120 === 0) {
          var gate = Module['perlinWebGpuGate'];
          var canvas = Module.canvas;
          console.warn('[webgpu] validation (' + repeats + ', canvas=' + (canvas ? canvas.width + 'x' + canvas.height : '?') +
            ', queue=' + JSON.stringify(gate ? gate.stats() : {}) + '): ' + message);
        }
      });
      console.info('[web] Hardware WebGPU validated: ' + Module.perlinWebGpuInfo.name);
      return true;
    } catch (e) {
      if (device) device.destroy();
      Module['perlinRendererOverride'] = 'gles';
      console.info('[web] WebGPU not usable (' + e.message + '); using WebGL 2');
      return false;
    }
  }

  // Canvas context types cannot be changed after acquisition. Restart the
  // page with an explicit WebGL override rather than reusing a locked canvas.
  var gpuFallbackStarted = false;
  function webGpuFailure(reason) {
    if (!Module.perlinWebGpuUsed || gpuFallbackStarted) return false;
    gpuFallbackStarted = true;
    console.warn('[web] ' + reason + '; restarting with WebGL 2');
    var url = new URL(location.href);
    url.searchParams.set('renderer', 'webgl');
    bootEl.hidden = false;
    setStatus('WebGPU failed. Restarting with WebGL 2...');
    // Bound the wait so a failed IndexedDB transaction cannot trap startup.
    Promise.race([saveState(), new Promise(function (resolve) { setTimeout(resolve, 1000); })])
      .finally(function () { location.replace(url.href); });
    return true;
  }

  // Static hosting needs no relay configuration. Only probe the optional
  // bundled development relay on the page's own loopback origin. Never send
  // Microsoft tokens to an arbitrary URL supplied by a query string.
  async function localRelayProbe(base, expected) {
    var controller = new AbortController();
    var timer = setTimeout(function () { controller.abort(); }, 3000);
    try {
      var probe = await fetch(base + '/ping', {cache: 'no-store', credentials: 'omit', redirect: 'error', signal: controller.signal});
      return probe.ok && (await probe.text()) === expected ? base : '';
    } catch (e) { return ''; }
    finally { clearTimeout(timer); }
  }

  async function resolveRelays() {
    var urls = ['', ''];
    if (['localhost', '127.0.0.1', '[::1]'].includes(location.hostname)) {
      urls = await Promise.all([
        localRelayProbe(new URL('__relay-https', location.href).href, 'perlin-relay'),
        localRelayProbe(new URL('__relay-nethernet', location.href).href, 'perlin-nethernet-relay-v1')
      ]);
    }
    if (!urls[0]) console.info('[web] Direct Microsoft sign-in; remote endpoints must allow browser requests');
    if (!urls[1]) console.info('[web] Direct NetherNet signaling; remote servers must support HTTPS and CORS');
    return urls;
  }

  // CSS controls layout; the platform polls these dimensions at the start
  // of every frame and alone synchronizes the backing buffer. Never synthesize
  // resize events: SDL already receives real window events and they can clear
  // a WebGL canvas even when its backing size did not change.
  function canvasViewport(canvas, density) {
    var rect = canvas.getBoundingClientRect();
    var dpr = Number.isFinite(density) && density > 0 ? density : 1;
    return [Math.max(0, Math.round(rect.width)), Math.max(0, Math.round(rect.height)),
            Math.max(0, Math.round(rect.width * dpr)), Math.max(0, Math.round(rect.height * dpr))];
  }

  // Downloads may be blocked when initiated by a synthetic click (notably Brave).
  // Keep an explicit user-activated link until dismissed; never revoke it on a timer before the click.
  function offerDownload(name, bytes) {
    var container = el('perlin-downloads');
    if (!container) return;
    var url = URL.createObjectURL(new Blob([bytes]));
    var row = document.createElement('div'); row.className = 'perlin-download';
    var link = document.createElement('a'); link.href = url; link.download = name; link.textContent = 'Save ' + name;
    var close = document.createElement('button'); close.type = 'button'; close.textContent = 'Dismiss';
    function remove() { URL.revokeObjectURL(url); row.remove(); }
    close.addEventListener('click', remove);
    row.appendChild(link); row.appendChild(close); row.perlinDismiss = remove;
    while (container.children.length >= 4) container.firstElementChild.perlinDismiss();
    container.appendChild(row);
    link.addEventListener('click', function () { setTimeout(remove, 1000); });
    if (document.pointerLockElement && document.exitPointerLock) document.exitPointerLock();
  }

  // Only continuous visible stalls are a reason to fall back. Browser callbacks
  // are throttled in hidden tabs, and transient canvas reconfiguration is normal.
  var lastGpuProbe = 0, gpuBlockedMs = 0;
  function reportGpuFrameReady(ready) {
    var now = performance.now();
    var elapsed = lastGpuProbe ? now - lastGpuProbe : 0;
    lastGpuProbe = now;
    if (ready || document.hidden || elapsed > 1000 || elapsed < 0) { gpuBlockedMs = 0; return; }
    gpuBlockedMs += elapsed;
    if (gpuBlockedMs > 20000) {
      var gate = Module['perlinWebGpuGate'];
      var detail = gate ? ' (' + JSON.stringify(gate.stats()) + ')' : '';
      webGpuFailure('WebGPU queue did not complete frames for 20 seconds' + detail);
    }
  }

  async function start() {
    if (starting || !runtimeReady) return;
    starting = true;
    try {
      var db = await openDb();
      setStatus('Restoring saved data...');
      await restoreState(db);
      var withSounds = await soundsCached(db);
      var prepared = await Promise.all([
        ensureSamples(db, withSounds),
        ensureClientAssets().catch(function (e) {
          console.warn('client assets unavailable: ' + e);
        })
      ]);
      persistence.then(function () {});
      setStatus('Starting...');
      setProgress(-1);
      await acquireWebGpu();
      await new Promise(function (resolve) { setTimeout(resolve, 30); });
      firstFrame = new Promise(function (resolve) { Module['onFirstFrame'] = resolve; });
      firstFrame.then(function () {
        bootEl.hidden = true;
        if (!withSounds) fetchSoundsInBackground(db, prepared[0]);
      });
      setInterval(saveState, 5000);
      window.addEventListener('pagehide', saveState);
      document.addEventListener('visibilitychange', function () { if (document.hidden) saveState(); });
      document.getElementById('canvas').focus();
      var relays = await resolveRelays();
      Module.perlinAuthRelay = relays[0];
      Module.perlinSignalingRelay = relays[1];
      console.info('[web] presentation bridge v3 (canvas backing verification, browser queue completion)');
      distrustFreshStamps();
      Module.callMain(['--nethernet']);
    } catch (e) {
      setProgress(-1);
      setStatus(String(e && e.message ? e.message : e) + '\nReload the page to retry.', true);
      bootEl.hidden = false;
      starting = false;
    }
  }

  window.Module = {
    canvas: el('canvas'),
    perlinSaveState: saveState,
    perlinWebGpuFailure: webGpuFailure,
    perlinGpuFrameReady: reportGpuFrameReady,
    'perlinCanvasViewport': function () { return canvasViewport(Module.canvas, window.devicePixelRatio); },
    'perlinWebGpuSubmitFrame': function () {
      if (Module.perlinWebGpuUsed && Module['perlinWebGpuGate']) Module['perlinWebGpuGate'].submit();
    },
    'perlinWebGpuFrameReady': function (depth) {
      var gate = Module['perlinWebGpuGate'];
      return Module.perlinWebGpuUsed && gate ? (gate.ready(depth) ? 1 : 0) : -1;
    },
    'perlinFramePresented': function () {
      if (Module['onFirstFrame']) {
        console.info('[web] first swapchain image presented');
        var done = Module['onFirstFrame'];
        Module['onFirstFrame'] = null;
        done();
      }
    },
    perlinOfferDownload: offerDownload,
    noInitialRun: true,
    print: function (text) { console.log(text); },
    printErr: function (text) { console.warn(text); },
    onAbort: function (what) {
      if (webGpuFailure('Engine aborted: ' + what)) return;
      bootEl.hidden = false;
      setStatus('The engine crashed: ' + what + '\nReload the page to restart.', true);
    },
    onRuntimeInitialized: function () {
      runtimeReady = true;
      begin();
    }
  };

  function begin() {
    if (window.__perlinNoIsolation) {
      setStatus(window.__perlinNoIsolation, true);
      return;
    }
    if (!window.crossOriginIsolated) {
      setStatus('Enabling cross-origin isolation...');
      return;
    }
    start();
  }

  if (window.__perlinNoIsolation) setStatus(window.__perlinNoIsolation, true);
  else setStatus('Loading engine...');
})();
