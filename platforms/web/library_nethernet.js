mergeInto(LibraryManager.library, {
  perlin_nn_js_begin__proxy: 'sync',
  perlin_nn_js_begin__sig: 'vip',
  perlin_nn_js_begin: function (generation, iceServersPtr) {
    var servers = iceServersPtr ? UTF8ToString(iceServersPtr) : '';
    var previous = globalThis.__perlinNN;
    generation = generation >>> 0;
    // Proxied calls from a retiring worker must never replace a newer peer.
    var lastGeneration = globalThis.__perlinNNGeneration;
    if (lastGeneration !== undefined && ((generation - lastGeneration) | 0) <= 0) return;
    globalThis.__perlinNNGeneration = generation;
    var nn = { generation: generation, state: 1, error: '', offer: '', pc: null,
               reliable: null, unreliable: null, sent: 0, received: 0 };
    globalThis.__perlinNN = nn;
    if (previous) {
      try { previous.pc.close(); } catch (e) {}
    }

    function fail(message) {
      if (globalThis.__perlinNN !== nn || nn.state === 4) return;
      nn.error = String(message) + ' (sent=' + nn.sent + ', received=' + nn.received + ')';
      nn.state = 4;
      if (Module['_perlin_nn_on_closed']) Module['_perlin_nn_on_closed'](nn.generation);
    }
    nn.fail = fail;

    function updateOpen() {
      if (globalThis.__perlinNN === nn && nn.state === 5 &&
          nn.reliable.readyState === 'open' && nn.unreliable.readyState === 'open') {
        nn.state = 3;
        console.log('[nethernet/web] both channels open');
      }
    }

    function deliver(isReliable, data) {
      if (globalThis.__perlinNN !== nn || nn.state === 4) return;
      var bytes = new Uint8Array(data);
      if (!bytes.length) return;
      var ptr = Module['_malloc'](bytes.length);
      if (!ptr) { fail('receive allocation failed'); return; }
      try {
        HEAPU8.set(bytes, ptr);
        if (++nn.received === 1) console.log('[nethernet/web] first incoming frame: ' + bytes.length + ' bytes');
        Module['_perlin_nn_on_message'](nn.generation, ptr, bytes.length, isReliable ? 1 : 0);
      } finally { Module['_free'](ptr); }
    }

    try {
      var urls = servers.split(',').map(function (s) { return s.trim(); }).filter(Boolean);
      var pc = new RTCPeerConnection({ iceServers: urls.length ? [{ urls: urls }] : [] });
      nn.pc = pc;
      nn.reliable = pc.createDataChannel('ReliableDataChannel');
      nn.unreliable = pc.createDataChannel('UnreliableDataChannel', { ordered: false, maxRetransmits: 0 });
      nn.reliable.binaryType = 'arraybuffer';
      nn.unreliable.binaryType = 'arraybuffer';
      nn.reliable.onopen = updateOpen;
      nn.unreliable.onopen = updateOpen;
      nn.updateOpen = updateOpen;
      nn.reliable.onclose = function () { fail('reliable data channel closed'); };
      nn.unreliable.onclose = function () { fail('unreliable data channel closed'); };
      nn.reliable.onerror = function (e) { fail('reliable data channel error: ' + (e.error || 'unknown')); };
      nn.unreliable.onerror = function (e) { fail('unreliable data channel error: ' + (e.error || 'unknown')); };
      nn.reliable.onmessage = function (e) { deliver(true, e.data); };
      nn.unreliable.onmessage = function (e) { deliver(false, e.data); };
      pc.onconnectionstatechange = function () {
        if (pc.connectionState === 'failed' || pc.connectionState === 'closed')
          fail('peer connection ' + pc.connectionState);
      };
      pc.oniceconnectionstatechange = function () {
        if (pc.iceConnectionState === 'failed') fail('ICE connection failed');
      };

      var finished = false, gatherTimer = 0;
      function publishOffer() {
        if (finished || globalThis.__perlinNN !== nn || nn.state === 4 || pc.iceGatheringState !== 'complete') return;
        finished = true;
        if (gatherTimer) clearTimeout(gatherTimer);
        var desc = pc.localDescription;
        if (!desc || !desc.sdp) { fail('no local description'); return; }
        nn.offer = desc.sdp;
        if (nn.state === 1) nn.state = 2;
      }
      pc.onicegatheringstatechange = function () {
        if (pc.iceGatheringState === 'complete') publishOffer();
      };
      pc.createOffer().then(function (offer) {
        return pc.setLocalDescription(offer);
      }).then(function () {
        if (pc.iceGatheringState === 'complete') publishOffer();
        else gatherTimer = setTimeout(function () {
          if (!finished && globalThis.__perlinNN === nn) fail('ICE gathering did not complete (check browser WebRTC privacy settings or network)');
        }, 18000);
      }).catch(function (e) { fail('createOffer: ' + e); });
    } catch (e) {
      fail(e);
    }
  },

  perlin_nn_js_state__proxy: 'sync',
  perlin_nn_js_state__sig: 'ii',
  perlin_nn_js_state: function (generation) {
    var nn = globalThis.__perlinNN;
    return nn && nn.generation === (generation >>> 0) ? nn.state : 0;
  },

  perlin_nn_js_offer__proxy: 'sync',
  perlin_nn_js_offer__sig: 'iipi',
  perlin_nn_js_offer: function (generation, out, capacity) {
    var nn = globalThis.__perlinNN;
    if (!nn || nn.generation !== (generation >>> 0)) return 0;
    return stringToUTF8(nn.offer, out, capacity);
  },

  perlin_nn_js_error__proxy: 'sync',
  perlin_nn_js_error__sig: 'iipi',
  perlin_nn_js_error: function (generation, out, capacity) {
    var nn = globalThis.__perlinNN;
    if (!nn || nn.generation !== (generation >>> 0)) return stringToUTF8('connection superseded', out, capacity);
    return stringToUTF8(nn.error, out, capacity);
  },

  perlin_nn_js_set_answer__proxy: 'sync',
  perlin_nn_js_set_answer__sig: 'vip',
  perlin_nn_js_set_answer: function (generation, sdpPtr) {
    var nn = globalThis.__perlinNN;
    if (!nn || nn.generation !== (generation >>> 0) || !nn.pc || nn.state !== 2) return;
    var sdp = UTF8ToString(sdpPtr);
    nn.pc.setRemoteDescription({ type: 'answer', sdp: sdp }).then(function () {
      if (globalThis.__perlinNN === nn && nn.state === 2) { nn.state = 5; nn.updateOpen(); }
    }).catch(function (e) {
      nn.fail('setRemoteDescription: ' + e);
    });
  },

  perlin_nn_js_send__proxy: 'sync',
  perlin_nn_js_send__sig: 'iipii',
  perlin_nn_js_send: function (generation, ptr, size, reliable) {
    var nn = globalThis.__perlinNN;
    if (!nn || nn.generation !== (generation >>> 0) || nn.state !== 3 || size <= 0) return 0;
    var channel = reliable ? nn.reliable : nn.unreliable;
    try {
      if (!channel || channel.readyState !== 'open') throw new Error('data channel not open');
      // A Wasm pthread heap is SharedArrayBuffer-backed. Pass an owned ArrayBuffer
      // to WebRTC; it is not required to accept shared-memory views.
      channel.send(HEAPU8.slice(ptr, ptr + size));
      if (++nn.sent === 1) console.log('[nethernet/web] first outgoing frame: ' + size + ' bytes');
      return 1;
    } catch (e) {
      if (reliable) nn.fail('reliable send failed: ' + e);
      return 0;
    }
  },

  perlin_nn_js_max_message__proxy: 'sync',
  perlin_nn_js_max_message__sig: 'ii',
  perlin_nn_js_max_message: function (generation) {
    var nn = globalThis.__perlinNN;
    if (!nn || nn.generation !== (generation >>> 0) || nn.state !== 3) return 0;
    var max = nn.pc.sctp ? nn.pc.sctp.maxMessageSize : 65536;
    return max === 0 || max === Infinity ? 262144 : Math.floor(Math.min(262144, max || 65536));
  },

  perlin_nn_js_stats__proxy: 'sync',
  perlin_nn_js_stats__sig: 'vip',
  perlin_nn_js_stats: function (generation, ptr) {
    var nn = globalThis.__perlinNN;
    if (nn && nn.generation !== (generation >>> 0)) nn = null;
    var index = Number(ptr) / 8;
    HEAPF64[index] = nn && Number.isFinite(nn.rtt) ? nn.rtt : -1;
    HEAPF64[index + 1] = nn ? (nn.reliable ? nn.reliable.bufferedAmount : 0) +
                             (nn.unreliable ? nn.unreliable.bufferedAmount : 0) : 0;
    HEAPF64[index + 2] = nn ? (nn.route || 0) : 0;
    if (!nn || !nn.pc || nn.statsPending) return;
    nn.statsPending = true;
    nn.pc.getStats().then(function (reports) {
      if (globalThis.__perlinNN !== nn) return;
      var pair = null;
      reports.forEach(function (report) {
        if (report.type === 'transport' && report.selectedCandidatePairId)
          pair = reports.get(report.selectedCandidatePairId) || pair;
      });
      if (!pair) reports.forEach(function (report) {
        if (report.type === 'candidate-pair' && report.nominated && report.state === 'succeeded') pair = report;
      });
      if (!pair) { nn.rtt = -1; nn.route = 0; return; }
      nn.rtt = Number.isFinite(pair.currentRoundTripTime) ? pair.currentRoundTripTime * 1000 : -1;
      var local = reports.get(pair.localCandidateId), remote = reports.get(pair.remoteCandidateId);
      nn.route = local && remote ? (local.candidateType === 'relay' || remote.candidateType === 'relay' ? 2 : 1) : 0;
    }).catch(function () { nn.rtt = -1; nn.route = 0; }).finally(function () { nn.statsPending = false; });
  },

  perlin_nn_js_close__proxy: 'sync',
  perlin_nn_js_close__sig: 'vi',
  perlin_nn_js_close: function (generation) {
    var nn = globalThis.__perlinNN;
    if (!nn || nn.generation !== (generation >>> 0)) return;
    globalThis.__perlinNN = null;
    if (nn && nn.pc) {
      try { nn.pc.close(); } catch (e) {}
    }
  }
});
