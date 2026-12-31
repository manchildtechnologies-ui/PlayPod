/* SPDX-License-Identifier: AGPL-3.0-or-later
 * PlayPod native PS5 Control Center Music Card & Lyrics Panel bridge.
 *
 * Runs inside SceShellUI's Hermes JS runtime before Sony's mc/homeCard bundle.
 * Coexists cleanly with ps5-spotify-card and Sony's built-in music services:
 *  - Chains Function.prototype.m if another payload already hooked it.
 *  - Uses Sony's USB Music serviceType (2), which requires no PSN and never
 *    conflicts with Spotify (1) or Apple Music (3).
 *  - Drives Sony's native Control Center ActionCardMusic (thumbnail, title,
 *    artist or live synced lyric line, Play/Pause/Next/Prev/Shuffle/Repeat/Volume).
 *  - Displays synced lyrics alongside the music card.
 */
(function (g) {
  'use strict';
  if (g.__ppcard) return;
  try { install(g); } catch (e) { g.__ppcard = { failed: String(e) }; }

  function install(g) {
    var LOCAL = 'http://127.0.0.1:9133';
    var KEY = '@PLAYPOD_KEY@';
    var ACCENT = '#4fc3f7';
    var realFetch = g.fetch;
    var S = g.__ppcard = { version: 5, req: null, active: false, status: null, lyricsOpen: true, logs: [] };

    /* ---- loopback helpers ---- */

    var logBuf = [], logTimer = null;
    function sendLog() {
      logTimer = null;
      if (!logBuf.length || !realFetch) return;
      var batch = [], bytes = 0;
      while (logBuf.length && bytes + logBuf[0].length + 1 <= 1400) {
        var s = logBuf.shift();
        batch.push(s);
        bytes += s.length + 1;
      }
      if (!batch.length && logBuf.length) batch.push(logBuf.shift().slice(0, 1400));
      if (logBuf.length) logTimer = setTimeout(sendLog, 250);
      try {
        realFetch.call(g, LOCAL + '/card/log', {
          method: 'POST',
          headers: { 'X-PlayPod-Card': KEY, 'Content-Type': 'text/plain' },
          body: batch.join('\n')
        }).catch(function () {});
      } catch (e) {}
    }
    function log() {
      var line = [].slice.call(arguments).join(' ');
      S.logs.push(line);
      if (S.logs.length > 120) S.logs.shift();
      logBuf.push(line);
      if (logBuf.length > 80) logBuf.shift();
      if (!logTimer) logTimer = setTimeout(sendLog, 250);
    }

    function api(path, method) {
      return realFetch.call(g, LOCAL + path, {
        method: method || 'GET',
        headers: { 'X-PlayPod-Card': KEY }
      });
    }

    function cmd(op, val) {
      var q = 'op=' + encodeURIComponent(op) + (val !== undefined ? '&v=' + encodeURIComponent(String(val)) : '');
      return api('/card/cmd?' + q, 'POST').then(function (r) { return r.ok; }, function () { return false; });
    }

    /* ---- cooperative require interception (chains cleanly with spcard.js) ---- */

    function catchRequire(done) {
      var prev = Object.getOwnPropertyDescriptor(Function.prototype, 'm');
      Object.defineProperty(Function.prototype, 'm', {
        configurable: true,
        set: function (mods) {
          if (prev && typeof prev.set === 'function') {
            try { prev.set.call(this, mods); } catch (e) {}
          } else {
            Object.defineProperty(this, 'm', { value: mods, writable: true, enumerable: true, configurable: true });
          }
          if (Array.isArray(mods) || (mods && typeof mods === 'object')) S.req = this;
        }
      });
      Promise.resolve().then(function () {
        if (!prev) {
          try { delete Function.prototype.m; } catch (e) {}
        }
        try { done(); } catch (e) { log('done error:', String(e)); }
      });
    }

    /* ---- Sony core module discovery ---- */

    var NM = null, Emitter = null, ReactLib = null, NativeLib = null;
    function findCore() {
      var caches = [g.base_dll && g.base_dll.c, S.req && S.req.c];
      for (var i = 0; i < caches.length; i++) {
        var c = caches[i];
        if (!c) continue;
        for (var k in c) {
          var x = c[k] && c[k].exports;
          if (!x) continue;
          try {
            if (!ReactLib && typeof x.createElement === 'function' && typeof x.useMemo === 'function' && !x.NativeModules) {
              ReactLib = x;
            }
            if (!NativeLib && x.NativeModules && x.StyleSheet && typeof x.StyleSheet.create === 'function') {
              NativeLib = x;
            }
            if (!NM && x.NativeModules && (x.NativeModules.VshNMMediaModule || x.NativeModules.VshNMPsnAccountModule)) {
              NM = x.NativeModules;
            }
            if (!Emitter && x.NativeModules && x.DeviceEventEmitter) {
              Emitter = x.DeviceEventEmitter;
            }
          } catch (e) {}
        }
      }
    }

    /* ---- React tree helpers ---- */

    function withProps(el, extra) {
      return ReactLib.cloneElement(el, extra);
    }
    function change(node, testRe, fn) {
      if (!node || typeof node !== 'object') return node;
      if (Array.isArray(node)) {
        var out = null;
        for (var i = 0; i < node.length; i++) {
          var next = change(node[i], testRe, fn);
          if (next !== node[i]) {
            if (!out) out = node.slice();
            out[i] = next;
          }
        }
        return out || node;
      }
      var props = node.props;
      if (props && typeof props.testID === 'string' && testRe.test(props.testID)) {
        return fn(node);
      }
      if (props && props.children !== undefined) {
        var nextChildren = change(props.children, testRe, fn);
        if (nextChildren !== props.children) return withProps(node, { children: nextChildren });
      }
      return node;
    }

    /* Reactive wrapper so panel & button redraw cleanly on status/lyrics ticks */
    var liveParts = [];
    var LivePart = null;
    function part(draw, keyFn) {
      if (!ReactLib) return null;
      if (!LivePart) {
        LivePart = function (p) { ReactLib.Component.call(this, p); this.shown = ''; };
        LivePart.prototype = Object.create(ReactLib.Component.prototype);
        LivePart.prototype.constructor = LivePart;
        LivePart.prototype.componentDidMount = function () { liveParts.push(this); };
        LivePart.prototype.componentWillUnmount = function () {
          var idx = liveParts.indexOf(this);
          if (idx >= 0) liveParts.splice(idx, 1);
        };
        LivePart.prototype.render = function () {
          try {
            this.shown = this.props.keyFn ? String(this.props.keyFn()) : '';
            return this.props.draw();
          } catch (e) { return null; }
        };
      }
      return ReactLib.createElement(LivePart, { key: 'pp-' + (keyFn ? keyFn.name || 'p' : 'p'), draw: draw, keyFn: keyFn });
    }
    function refreshParts() {
      for (var i = liveParts.length - 1; i >= 0; i--) {
        var p = liveParts[i];
        try {
          var next = p.props.keyFn ? String(p.props.keyFn()) : '';
          if (next !== p.shown) p.forceUpdate();
        } catch (e) {}
      }
      try { moveCard(); } catch (e) {}
    }

    var Safe = null;
    function safely(child) {
      if (!ReactLib) return null;
      if (!Safe) {
        Safe = function (p) { ReactLib.Component.call(this, p); this.state = { failed: false }; };
        Safe.prototype = Object.create(ReactLib.Component.prototype);
        Safe.prototype.constructor = Safe;
        Safe.getDerivedStateFromError = function () { return { failed: true }; };
        Safe.prototype.componentDidCatch = function (e) { log('panel render err:', String(e)); };
        Safe.prototype.render = function () { return this.state.failed ? null : this.props.children; };
      }
      return ReactLib.createElement(Safe, {}, child);
    }

    /* ---- hooked Sony objects ---- */

    var miniSvc = null;
    var miniProto = null;
    var realUpdateMeta = null;
    var realUpdateCard = null;
    var realRemoveCard = null;
    var realOnContext = null;
    var realHandlePlayPause = null;
    var realGetNowPlaying = null;
    var realGetCardDescs = null;
    var realIsInstalled = null;
    var basePlayers = [];
    var realEmit = null;
    var realGetServiceType = null;
    var realGetPlayInfo = null;
    var realGetCapabilities = null;
    var realValidService = null;
    var realIsPlaying = null;
    var realGetTime = null;
    var realPlayerCommand = null;
    var realSeekMedia = null;
    var realSetMediaTime = null;
    var realGetMediaVolume = null;
    var realSetMediaVolume = null;
    var realGetMediaMute = null;
    var realSetMediaMute = null;
    var nativeServiceActive = false;
    var cardShown = false;
    var loggedAddCard = false;
    var controlsFound = false;

    /* Sony ServiceTypes: CurrentService=0, Spotify=1, USB=2, AppleMusic=3 */
    var PLAYPOD_SERVICE = 2;
    var PLAYPOD_SRC_ID = 9133;

    function isPlayPodActive(st) {
      return !!st && (st.state === 'playing' || st.state === 'paused' || st.state === 'loading');
    }

    function artUri(st) {
      return LOCAL + '/card/art?k=' + KEY + '&v=' + encodeURIComponent((st && st.cover) || 'default');
    }
    function iconUri() {
      return LOCAL + '/card/icon?k=' + KEY;
    }
    function bgUri() {
      return LOCAL + '/card/bg?k=' + KEY;
    }

    function formatClock(ms) {
      var s = Math.max(0, Math.floor((Number(ms) || 0) / 1000));
      var m = Math.floor(s / 60), r = s % 60;
      return m + ':' + (r < 10 ? '0' : '') + r;
    }

    function makePlayInfo(st) {
      var playing = st.state === 'playing';
      var isAir = st.source === 'airplay';
      var title = st.title || (isAir ? 'AirPlay Audio' : 'PlayPod');
      var artist = st.artist || (isAir ? 'AirPlay' : 'PlayPod');
      var album = st.album || (isAir ? 'PlayPod Â· AirPlay' : 'PlayPod');
      var subtitle = (S.lyricsOpen && st.line) ? ('\u266a ' + st.line) : artist;
      var uri = 'playpod:' + (st.id || st.source || 'track');
      var art = artUri(st);
      return {
        result: 0,
        serviceType: PLAYPOD_SERVICE,
        srcId: PLAYPOD_SRC_ID,
        srcType: 512,
        deviceId: 'playpod',
        playbackSource: 2,
        srcUri: uri,
        contextUri: 'playpod:queue',
        mediaId: st.id || 'playpod',
        mediaName: title,
        title: title,
        artistName: artist,
        artist: artist,
        albumName: album,
        album: album,
        additionalAttribute1: subtitle,
        coverArtUri: art,
        thumbnailUri: art,
        durationMs: Number(st.dur) || 0,
        progressMs: Number(st.pos) || 0,
        playState: playing ? 1 : 2,
        playbackState: playing ? 1 : 2,
        isPlaying: playing,
        shuffle: !!st.shuffle,
        shuffleMode: st.shuffle ? 1 : 0,
        repeat: Number(st.repeat) || 0,
        canPlay: true,
        canPause: true,
        canNext: !isAir,
        canPrevious: !isAir,
        canSeek: !isAir && (Number(st.dur) || 0) > 0,
        volume: Number(st.vol) || 100
      };
    }

    /* ---- Frosted-glass Control Center Thumbnail + Live Lyrics Graphic Panel ---- */

    var CARD = 1040, CARD_GAP = 24, CARD_ROOM = 172;
    var cardMove = { by: 0, left: CARD_ROOM, x: null, draw: null };
    var PANEL = { left: CARD_ROOM + CARD + CARD_GAP, bottom: 190, width: 612, height: 810 };

    function panelKey() {
      if (!S.active || nativeServiceActive || !S.lyricsOpen || !S.status) return '';
      var st = S.status;
      return [st.state, st.source, st.title, st.artist, st.cover, st.lyrics, st.prev, st.line, st.next, Math.floor((st.pos || 0) / 1000)].join('|');
    }
    function moveBy() {
      return panelKey() ? Math.max(0, cardMove.left - CARD_ROOM) : 0;
    }
    function placeCard(card) {
      var flat = NativeLib.StyleSheet.flatten;
      var left = (flat(card.props.style) || {}).left;
      cardMove.left = left >= 0 ? left : CARD_ROOM;
      cardMove.by = moveBy();
      PANEL.left = cardMove.left - cardMove.by + CARD + CARD_GAP;
      if (!cardMove.x && NativeLib.Animated) cardMove.x = new NativeLib.Animated.Value(0);
      var inside = card.props.children;
      var look = inside && inside.props && flat(inside.props.style);
      if (cardMove.x && look && Array.isArray(look.transform)) {
        inside = withProps(inside, { style: Object.assign({}, look, { transform: look.transform.concat({ translateX: cardMove.x }) }) });
      }
      return withProps(card, { style: [card.props.style, { left: cardMove.left - cardMove.by }], children: inside });
    }
    function moveCard() {
      var from = cardMove.by, to = moveBy();
      if (!cardMove.draw || !cardMove.x || from === to) return;
      cardMove.x.stopAnimation();
      cardMove.x.setValue(to - from);
      cardMove.draw(function (n) { return n + 1; });
      NativeLib.Animated.timing(cardMove.x, { toValue: 0, duration: 240, useNativeDriver: true }).start();
    }

    function renderLyricsPanel() {
      if (!panelKey() || !ReactLib || !NativeLib) return null;
      var st = S.status;
      var View = NativeLib.View, Text = NativeLib.Text, Image = NativeLib.Image;
      var sizes = NativeLib.FontSizePS;
      if (!View || !Text || !sizes) return null;

      var isAir = st.source === 'airplay';
      var title = st.title || (isAir ? 'AirPlay Audio' : 'PlayPod');
      var artist = st.artist || (isAir ? 'AirPlay' : 'PlayPod');
      var badge = isAir ? 'PLAYPOD \u00b7 AIRPLAY' : 'PLAYPOD';
      var playing = st.state === 'playing';
      var dur = Number(st.dur) || 0;
      var pos = Number(st.pos) || 0;
      var pct = dur > 0 ? Math.max(0, Math.min(100, Math.round((pos / dur) * 100))) : 0;

      var hasLyrics = !!(st.line || st.prev || st.next);
      var lyricState = Number(st.lyrics) || 0;
      var emptyMsg = lyricState === 1 ? 'Searching synced lyrics...'
                   : lyricState === 3 ? 'No synced lyrics found for this track'
                   : 'Synced lyrics appear here automatically';

      var lyricNodes = hasLyrics ? [
        ReactLib.createElement(Text, {
          key: 'prev', numberOfLines: 2,
          style: { fontSize: sizes.SizeSmall, color: '#ffffff', opacity: 0.42, textAlign: 'center', marginBottom: 18 }
        }, st.prev || ' '),
        ReactLib.createElement(View, {
          key: 'cur-wrap',
          style: {
            backgroundColor: 'rgba(79, 195, 247, 0.16)',
            borderLeftWidth: 4,
            borderLeftColor: ACCENT,
            borderRadius: 14,
            paddingVertical: 16,
            paddingHorizontal: 20,
            marginBottom: 18,
            width: '100%'
          }
        }, ReactLib.createElement(Text, {
          key: 'cur', numberOfLines: 3,
          style: { fontSize: sizes.SizeLarge, fontWeight: 'bold', color: '#ffffff', textAlign: 'center' }
        }, st.line || '\u266a')),
        ReactLib.createElement(Text, {
          key: 'next', numberOfLines: 2,
          style: { fontSize: sizes.SizeSmall, color: '#ffffff', opacity: 0.50, textAlign: 'center' }
        }, st.next || ' ')
      ] : [
        ReactLib.createElement(Text, {
          key: 'empty', numberOfLines: 2,
          style: { fontSize: sizes.SizeMedium, color: '#ffffff', opacity: 0.55, textAlign: 'center' }
        }, emptyMsg)
      ];

      return safely(ReactLib.createElement(View, {
        testID: 'playpod-cc-lyrics-panel',
        lightMat: 'auto',
        style: {
          position: 'absolute',
          left: PANEL.left,
          bottom: PANEL.bottom,
          width: PANEL.width,
          height: PANEL.height,
          borderRadius: 22,
          backgroundColor: 'rgba(10, 14, 24, 0.96)',
          borderWidth: 1.5,
          borderColor: 'rgba(79, 195, 247, 0.35)',
          padding: 32,
          alignItems: 'center'
        }
      }, [
        /* Top badge pill with Neon PlayPod Icon */
        ReactLib.createElement(View, {
          key: 'badge-row',
          style: { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', width: '100%', marginBottom: 20 }
        }, [
          ReactLib.createElement(View, {
            key: 'brand-left',
            style: { flexDirection: 'row', alignItems: 'center' }
          }, [
            Image ? ReactLib.createElement(Image, {
              key: 'pp-icon',
              source: { uri: iconUri() },
              style: { width: 34, height: 34, borderRadius: 8, marginRight: 10 }
            }) : null,
            ReactLib.createElement(View, {
              key: 'pill',
              style: {
                backgroundColor: 'rgba(79, 195, 247, 0.18)',
                borderRadius: 12,
                borderWidth: 1,
                borderColor: 'rgba(79, 195, 247, 0.45)',
                paddingVertical: 5,
                paddingHorizontal: 14
              }
            }, ReactLib.createElement(Text, {
              style: { fontSize: sizes.SizeXSmall, fontWeight: 'bold', color: ACCENT }
            }, badge))
          ]),
          ReactLib.createElement(Text, {
            key: 'state',
            style: { fontSize: sizes.SizeXSmall, color: '#ffffff', opacity: 0.65 }
          }, playing ? 'NOW PLAYING' : 'PAUSED')
        ]),

        /* Framed cover art thumbnail */
        ReactLib.createElement(View, {
          key: 'art-frame',
          style: {
            width: 248,
            height: 248,
            borderRadius: 22,
            backgroundColor: 'rgba(255, 255, 255, 0.06)',
            borderWidth: 2,
            borderColor: 'rgba(255, 255, 255, 0.18)',
            padding: 6,
            marginBottom: 20,
            alignItems: 'center',
            justifyContent: 'center'
          }
        }, Image ? ReactLib.createElement(Image, {
          key: 'img-' + (st.cover || 'default'),
          source: { uri: artUri(st) },
          style: { width: 232, height: 232, borderRadius: 16 }
        }) : null),

        /* Track title + artist */
        ReactLib.createElement(Text, {
          key: 'title', numberOfLines: 1,
          style: { fontSize: sizes.SizeLarge, fontWeight: 'bold', color: '#ffffff', textAlign: 'center', width: '100%', marginBottom: 6 }
        }, title),
        ReactLib.createElement(Text, {
          key: 'artist', numberOfLines: 1,
          style: { fontSize: sizes.SizeSmall, color: '#b8d4e8', textAlign: 'center', width: '100%', marginBottom: 14 }
        }, artist),

        /* Slim progress bar */
        dur > 0 ? ReactLib.createElement(View, {
          key: 'prog-wrap',
          style: { width: '100%', marginBottom: 20 }
        }, [
          ReactLib.createElement(View, {
            key: 'bar-bg',
            style: { width: '100%', height: 5, borderRadius: 3, backgroundColor: 'rgba(255, 255, 255, 0.14)', overflow: 'hidden' }
          }, ReactLib.createElement(View, {
            style: { width: pct + '%', height: 5, borderRadius: 3, backgroundColor: ACCENT }
          })),
          ReactLib.createElement(View, {
            key: 'times',
            style: { flexDirection: 'row', justifyContent: 'space-between', marginTop: 6 }
          }, [
            ReactLib.createElement(Text, { key: 't0', style: { fontSize: sizes.SizeXSmall, color: '#ffffff', opacity: 0.55 } }, formatClock(pos)),
            ReactLib.createElement(Text, { key: 't1', style: { fontSize: sizes.SizeXSmall, color: '#ffffff', opacity: 0.55 } }, formatClock(dur))
          ])
        ]) : null,

        /* Live synced lyrics glass card */
        ReactLib.createElement(View, {
          key: 'lyrics-box',
          style: {
            width: '100%',
            flex: 1,
            borderRadius: 18,
            backgroundColor: 'rgba(255, 255, 255, 0.05)',
            borderWidth: 1,
            borderColor: 'rgba(255, 255, 255, 0.10)',
            paddingHorizontal: 18,
            paddingVertical: 16,
            justifyContent: 'center',
            alignItems: 'center'
          }
        }, lyricNodes)
      ]));
    }

    function hookPanelLayer(x) {
      var memo = x && x.PopupBaseMat && x.default;
      var real = memo && memo.type;
      if (typeof real !== 'function' || real.__ppcard) return;
      function popupWithPlayPod(props) {
        var again = ReactLib ? ReactLib.useState(0)[1] : null;
        var r = real.apply(this, arguments);
        if (!props || props.menuWidth !== CARD || !ReactLib || !NativeLib) return r;
        if (!props.showPopup) {
          if (cardMove.draw === again) cardMove.draw = null;
          return r;
        }
        try {
          return change(r, /^fc-popup$/, function (card) {
            if (cardMove.draw !== again) { cardMove.draw = again; cardMove.by = 0; }
            return [placeCard(card), part(renderLyricsPanel, panelKey)];
          });
        } catch (e) { return r; }
      }
      popupWithPlayPod.__ppcard = true;
      memo.type = popupWithPlayPod;
      log('PlayPod lyrics panel layer hooked');
    }

    /* ---- Small Control Center ActionCard graphic (Thumbnail + Live Lyrics) ---- */

    var loggedSmallCard = false;
    function collectTestIds(node, out) {
      if (!node || typeof node !== 'object' || out.length >= 25) return;
      if (Array.isArray(node)) { for (var i = 0; i < node.length; i++) collectTestIds(node[i], out); return; }
      if (node.props) {
        if (typeof node.props.testID === 'string') out.push(node.props.testID);
        if (node.props.children) collectTestIds(node.props.children, out);
      }
    }

    function smallCardKey() {
      if (!S.active || nativeServiceActive || !S.status) return '';
      var st = S.status;
      return [S.lyricsOpen ? 1 : 0, st.state, st.source, st.title, st.artist, st.cover, st.line, st.next].join('|');
    }

    function renderSmallCardBackground() {
      if (!S.active || nativeServiceActive || !ReactLib || !NativeLib || !NativeLib.Image) return null;
      return safely(ReactLib.createElement(NativeLib.Image, {
        key: 'playpod-ac-fullbg',
        testID: 'playpod-ac-fullbg',
        pointerEvents: 'none',
        source: { uri: bgUri() },
        resizeMode: 'cover',
        style: {
          position: 'absolute',
          left: 0,
          right: 0,
          top: 0,
          bottom: 0,
          width: 520,
          height: 810
        }
      }));
    }

    function renderSmallCardGraphic() {
      if (!smallCardKey() || !S.lyricsOpen || !ReactLib || !NativeLib) return null;
      var st = S.status;
      var View = NativeLib.View, Text = NativeLib.Text, Image = NativeLib.Image;
      var sizes = NativeLib.FontSizePS;
      if (!View || !Text || !sizes) return null;
      var isAir = st.source === 'airplay';
      var badge = isAir ? 'PLAYPOD \u00b7 AIRPLAY' : 'PLAYPOD';
      var title = st.title || (isAir ? 'AirPlay Audio' : 'PlayPod');
      var artist = st.artist || (isAir ? 'AirPlay' : 'PlayPod');
      var hasLyrics = !!(st.line || st.prev || st.next);
      var lyricState = Number(st.lyrics) || 0;
      var emptyMsg = lyricState === 1 ? 'Searching synced lyrics...'
                   : lyricState === 3 ? 'No synced lyrics for this track'
                   : 'Synced lyrics appear here';

      /* Seamless full-width top stage (520x492) with matching card-bg.png art behind
         the framed thumbnail and synced lyrics, flowing directly into the full-card
         background behind the progress bar and playback controls below. */
      return safely(ReactLib.createElement(View, {
        key: 'playpod-ac-stage',
        testID: 'playpod-ac-stage',
        pointerEvents: 'none',
        style: {
          position: 'absolute',
          left: 0,
          right: 0,
          top: 0,
          height: 448,
          backgroundColor: '#060b16',
          overflow: 'hidden'
        }
      }, [
        Image ? ReactLib.createElement(Image, {
          key: 'stage-bg',
          source: { uri: bgUri() },
          resizeMode: 'cover',
          style: { position: 'absolute', left: 0, top: 0, width: 520, height: 810 }
        }) : null,
        ReactLib.createElement(View, {
          key: 'stage-content',
          style: {
            position: 'absolute',
            left: 0,
            right: 0,
            top: 0,
            bottom: 0,
            paddingHorizontal: 22,
            paddingTop: 14,
            paddingBottom: 10,
            flexDirection: 'column',
            justifyContent: 'space-between'
          }
        }, [
          /* Top bar: Neon PlayPod icon + brand pill (clean right side; PAUSED badge only when paused) */
          ReactLib.createElement(View, {
            key: 'hdr',
            style: { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', marginBottom: 10 }
          }, [
            ReactLib.createElement(View, {
              key: 'brand',
              style: { flexDirection: 'row', alignItems: 'center' }
            }, [
              Image ? ReactLib.createElement(Image, {
                key: 'pp-ic',
                source: { uri: iconUri() },
                style: { width: 40, height: 40, borderRadius: 10, marginRight: 10 }
              }) : null,
              ReactLib.createElement(View, {
                key: 'pill',
                style: {
                  backgroundColor: 'rgba(10, 22, 46, 0.80)',
                  borderRadius: 10,
                  borderWidth: 1,
                  borderColor: 'rgba(79, 195, 247, 0.55)',
                  paddingVertical: 4,
                  paddingHorizontal: 12
                }
              }, ReactLib.createElement(Text, {
                style: { fontSize: sizes.SizeXSmall, fontWeight: 'bold', color: ACCENT }
              }, badge))
            ]),
            st.state !== 'playing' ? ReactLib.createElement(Text, {
              key: 'st',
              style: { fontSize: sizes.SizeXSmall, color: '#ffffff', opacity: 0.78 }
            }, 'PAUSED') : null
          ]),

          /* Framed cover thumbnail + track title/artist */
          ReactLib.createElement(View, {
            key: 'track-row',
            style: { flexDirection: 'row', alignItems: 'center', marginBottom: 12 }
          }, [
            ReactLib.createElement(View, {
              key: 'thumb-box',
              style: {
                width: 128,
                height: 128,
                borderRadius: 16,
                backgroundColor: 'rgba(8, 14, 28, 0.80)',
                borderWidth: 2,
                borderColor: 'rgba(79, 195, 247, 0.65)',
                padding: 4,
                marginRight: 16,
                alignItems: 'center',
                justifyContent: 'center'
              }
            }, Image ? ReactLib.createElement(Image, {
              key: 'img-' + (st.cover || 'default'),
              source: { uri: artUri(st) },
              style: { width: 116, height: 116, borderRadius: 12 }
            }) : null),
            ReactLib.createElement(View, {
              key: 'info',
              style: { flex: 1 }
            }, [
              ReactLib.createElement(Text, {
                key: 'title', numberOfLines: 2,
                style: { fontSize: sizes.SizeLarge, fontWeight: 'bold', color: '#ffffff', marginBottom: 6 }
              }, title),
              ReactLib.createElement(Text, {
                key: 'artist', numberOfLines: 1,
                style: { fontSize: sizes.SizeSmall, color: '#cce6ff' }
              }, artist)
            ])
          ]),

          /* Translucent frosted-glass lyrics stage */
          ReactLib.createElement(View, {
            key: 'lyrics-box',
            style: {
              flex: 1,
              borderRadius: 18,
              backgroundColor: 'rgba(6, 11, 24, 0.72)',
              borderWidth: 1,
              borderColor: 'rgba(79, 195, 247, 0.28)',
              paddingHorizontal: 16,
              paddingVertical: 14,
              justifyContent: 'center',
              alignItems: 'center'
            }
          }, hasLyrics ? [
            ReactLib.createElement(Text, {
              key: 'prev', numberOfLines: 1,
              style: { fontSize: sizes.SizeSmall, color: '#ffffff', opacity: 0.48, textAlign: 'center', marginBottom: 10 }
            }, st.prev || ' '),
            ReactLib.createElement(View, {
              key: 'cur-wrap',
              style: {
                backgroundColor: 'rgba(79, 195, 247, 0.24)',
                borderLeftWidth: 4,
                borderLeftColor: ACCENT,
                borderRadius: 12,
                paddingVertical: 10,
                paddingHorizontal: 14,
                marginBottom: 10,
                width: '100%'
              }
            }, ReactLib.createElement(Text, {
              key: 'cur', numberOfLines: 2,
              style: { fontSize: sizes.SizeMedium, fontWeight: 'bold', color: '#ffffff', textAlign: 'center' }
            }, st.line || '\u266a')),
            ReactLib.createElement(Text, {
              key: 'nxt', numberOfLines: 1,
              style: { fontSize: sizes.SizeSmall, color: '#ffffff', opacity: 0.54, textAlign: 'center' }
            }, st.next || ' ')
          ] : [
            ReactLib.createElement(Text, {
              key: 'empty', numberOfLines: 2,
              style: { fontSize: sizes.SizeSmall, color: '#ffffff', opacity: 0.65, textAlign: 'center' }
            }, emptyMsg)
          ])
        ])
      ]));
    }

    function hookSmallCard(Player) {
      var proto = Player && Player.prototype;
      if (!proto || typeof proto.render !== 'function' || typeof proto.buildMetaStrings !== 'function' || proto.render.__ppcard_small) return;
      var real = proto.render;
      proto.render = function () {
        var r = real.apply(this, arguments);
        if (!this.props || this.props.serviceType !== PLAYPOD_SERVICE || !S.active || nativeServiceActive) return r;
        if (!loggedSmallCard) {
          loggedSmallCard = true;
          try {
            var ids = [];
            collectTestIds(r, ids);
            var st = NativeLib && NativeLib.StyleSheet ? NativeLib.StyleSheet.flatten(r && r.props && r.props.style) : null;
            log('SmallCard hooked! testIDs=' + ids.join(',') + ' style=' + JSON.stringify(st || {}));
          } catch (e) {}
        }
        try {
          if (r && r.props && ReactLib) {
            var kids = [].concat(r.props.children || []);
            return withProps(r, { children: [part(renderSmallCardBackground, smallCardKey)].concat(kids, [part(renderSmallCardGraphic, smallCardKey)]) });
          }
        } catch (e) {}
        return r;
      };
      proto.render.__ppcard_small = true;
      log('Small Control Center ActionCard component hooked');
    }

    // The small card and the drawer use the same selector with different IDs.
    function setShuffle(on) {
      return cmd('shuffle', on ? 1 : 0).then(function (ok) {
        if (ok && S.active && !nativeServiceActive && S.status) {
          S.status.shuffle = on ? 1 : 0;
          pushUpdate(S.status);
        }
        return { result: ok ? 0 : -1 };
      });
    }

    function hookOptionsMenu(exp) {
      var made = exp && exp.default;
      var real = made && typeof made === 'object' && made.$$typeof && made.render;
      if (typeof real !== 'function' || real.__ppcard_opt) return;
      made.render = function () {
        var r = real.apply(this, arguments);
        made.render = real;
        try {
          var proto = r && r.type && r.type.prototype;
          var build = proto && proto.buildMenuItems;
          if (typeof build === 'function' && !build.__ppcard_opt) {
            proto.buildMenuItems = function () {
              var items = build.apply(this, arguments);
              var p = this.props || {};
              if (p.serviceType !== PLAYPOD_SERVICE || !S.active || nativeServiceActive || !Array.isArray(items) || !items.length) return items;
              try {
                if (!S.status || S.status.source === 'airplay') return items;
                return change(items, /^(ac-)?playback-options-popup-shuffle-item$/, function (item) {
                  return withProps(item, {
                    value: S.status.shuffle ? 'shuffle_on' : 'shuffle_off',
                    onValueChange: function (v) {
                      if (v === 'shuffle_on' || v === 'shuffle_off') return setShuffle(v === 'shuffle_on');
                      return item.props.onValueChange.apply(this, arguments);
                    }
                  });
                });
              } catch (e) { log('Shuffle menu error:', String(e)); return items; }
            };
            proto.buildMenuItems.__ppcard_opt = true;
            log('PlayPod Shuffle selector connected');
          }
        } catch (e) {}
        return r;
      };
      made.render.__ppcard_opt = true;
    }

    /* ---- MiniPlayerService & ActionCard hooks ---- */

    function patchMusicCardData(target) {
      if (!target || typeof target !== 'object' || !S.active || nativeServiceActive) return;
      var bg = { uri: bgUri() };
      target.coverImage = bg;
      target.backgroundImage = bg;
      if (target.header && typeof target.header === 'object') {
        target.header.identifierIcon1Uri = iconUri();
        target.header.imageUri = iconUri();
      }
    }

    function inspectMiniInstance(inst, via) {
      if (miniSvc) return;
      miniSvc = inst;
      log('MiniSvc captured via ' + via);
      if (inst.client && typeof inst.client.addActionCard === 'function' && !inst.client.addActionCard.__ppcard) {
        var origAdd = inst.client.addActionCard;
        inst.client.addActionCard = function (a, b) {
          try {
            if (b && b.id === 'music-action-card-id' && b.data) patchMusicCardData(b.data);
          } catch (e) {}
          return origAdd.apply(this, arguments);
        };
        inst.client.addActionCard.__ppcard = true;
      }
      if (inst.client && typeof inst.client.updateActionCard === 'function' && !inst.client.updateActionCard.__ppcard) {
        var origUpd = inst.client.updateActionCard;
        inst.client.updateActionCard = function (a) {
          try {
            if (a && a.id === 'music-action-card-id' && a.changed) patchMusicCardData(a.changed);
          } catch (e) {}
          return origUpd.apply(this, arguments);
        };
        inst.client.updateActionCard.__ppcard = true;
      }
    }

    function hookMiniPlayerService(Service) {
      var proto = Service && Service.prototype;
      if (!proto || typeof proto.onContextChange !== 'function' || typeof proto.removeCard !== 'function' ||
          typeof proto.musicCoreReleased !== 'function' || proto.__ppcard) return;
      proto.__ppcard = true;
      miniProto = proto;
      realOnContext = proto.onContextChange;
      realRemoveCard = proto.removeCard;
      realUpdateMeta = typeof proto.updateMusicMetadata === 'function' ? proto.updateMusicMetadata : null;
      realUpdateCard = typeof proto.updateCard === 'function' ? proto.updateCard : null;
      realHandlePlayPause = typeof proto.handlePlayPauseStop === 'function' ? proto.handlePlayPauseStop : null;
      realGetNowPlaying = typeof proto.getServiceNowPlayingString === 'function' ? proto.getServiceNowPlayingString : null;
      realGetCardDescs = typeof proto.getCardDescsByServiceType === 'function' ? proto.getCardDescsByServiceType : null;
      realIsInstalled = typeof proto.isServiceTitleInstalled === 'function' ? proto.isServiceTitleInstalled : null;

      proto.onContextChange = function (x) {
        inspectMiniInstance(this, 'onContextChange');
        if (S.active && !nativeServiceActive && x && x.connectionStatus && x.connectionStatus.signedIn === 'no') {
          x = Object.assign({}, x, { connectionStatus: Object.assign({}, x.connectionStatus, { signedIn: 'yes' }) });
        }
        return realOnContext.call(this, x);
      };

      if (realGetNowPlaying) {
        proto.getServiceNowPlayingString = function () {
          inspectMiniInstance(this, 'getServiceNowPlayingString');
          if (S.active && !nativeServiceActive && S.status) {
            return S.status.source === 'airplay' ? 'PlayPod \u00b7 AirPlay' : 'PlayPod';
          }
          return realGetNowPlaying.apply(this, arguments);
        };
      }

      if (realGetCardDescs) {
        proto.getCardDescsByServiceType = function () {
          inspectMiniInstance(this, 'getCardDescsByServiceType');
          if (S.active && !nativeServiceActive && S.status) {
            var st = S.status;
            var d1 = st.artist || (st.source === 'airplay' ? 'AirPlay' : 'PlayPod');
            var d2 = (S.lyricsOpen && st.line) ? ('\u266a ' + st.line) : (st.album || 'PlayPod');
            return { desc1: d1, desc2: d2 };
          }
          return realGetCardDescs.apply(this, arguments);
        };
      }

      if (realIsInstalled) {
        proto.isServiceTitleInstalled = function (svcType) {
          inspectMiniInstance(this, 'isServiceTitleInstalled');
          if (S.active && !nativeServiceActive && svcType === PLAYPOD_SERVICE) return true;
          return realIsInstalled.apply(this, arguments);
        };
      }

      if (realUpdateMeta) {
        proto.updateMusicMetadata = function () {
          inspectMiniInstance(this, 'updateMusicMetadata');
          return realUpdateMeta.apply(this, arguments);
        };
      }

      if (realUpdateCard) {
        proto.updateCard = function () {
          inspectMiniInstance(this, 'updateCard');
          return realUpdateCard.apply(this, arguments);
        };
      }

      proto.removeCard = function () {
        inspectMiniInstance(this, 'removeCard');
        if (S.active && !nativeServiceActive && !arguments[0]) return;
        return realRemoveCard.apply(this, arguments);
      };

      var extra = Object.getOwnPropertyNames(proto);
      for (var i = 0; i < extra.length; i++) {
        (function (m) {
          if (m === 'constructor' || m === 'onContextChange' || m === 'updateMusicMetadata' || m === 'updateCard' ||
              m === 'removeCard' || m === 'getServiceNowPlayingString' || m === 'getCardDescsByServiceType' || m === 'isServiceTitleInstalled') return;
          if (typeof proto[m] !== 'function' || proto[m].__ppcard_cap) return;
          var orig = proto[m];
          proto[m] = function () {
            inspectMiniInstance(this, m);
            return orig.apply(this, arguments);
          };
          proto[m].__ppcard_cap = true;
        })(extra[i]);
      }
    }

    function hookBasePlayer(exp) {
      var BP = exp && exp.BasePlayer;
      var proto = BP && BP.prototype;
      if (!proto || typeof proto.emit !== 'function' || proto.__ppcard) return;
      proto.__ppcard = true;
      realEmit = proto.emit;
      proto.emit = function () {
        if (basePlayers.indexOf(this) < 0) basePlayers.push(this);
        return realEmit.apply(this, arguments);
      };
    }

    function inspectModule(exp) {
      if (!exp) return;
      try { hookBasePlayer(exp); } catch (e) {}
      try { hookMiniPlayerService(exp.default || exp); } catch (e) {}
      try { hookPanelLayer(exp); } catch (e) {}
      try { if (exp.default) hookSmallCard(exp.default); } catch (e) {}
      try { hookOptionsMenu(exp); } catch (e) {}
    }

    function hookMediaModule() {
      var media = NM && NM.VshNMMediaModule;
      if (!media || media.__ppcard) return !!media;
      media.__ppcard = true;

      if (typeof media.GetCurrentServiceType === 'function') {
        realGetServiceType = media.GetCurrentServiceType.bind(media);
        try {
          media.GetCurrentServiceType = function () {
            var args = arguments;
            return Promise.resolve(realGetServiceType.apply(null, args)).then(function (r) {
              var t = r && typeof r === 'object' ? r.serviceType : r;
              nativeServiceActive = (typeof t === 'number' && t > 0);
              if (!nativeServiceActive && S.active) {
                return (r && typeof r === 'object') ? Object.assign({}, r, { serviceType: PLAYPOD_SERVICE, result: 0 }) : PLAYPOD_SERVICE;
              }
              return r;
            }, function () {
              return S.active ? { result: 0, serviceType: PLAYPOD_SERVICE } : { result: 0, serviceType: 0 };
            });
          };
        } catch (e) {}
      }

      if (typeof media.GetCurrentPlayInfo === 'function') {
        realGetPlayInfo = media.GetCurrentPlayInfo.bind(media);
        try {
          media.GetCurrentPlayInfo = function () {
            var args = arguments;
            return Promise.resolve(realGetPlayInfo.apply(null, args)).then(function (info) {
              var hasNative = info && info.result === 0 && info.srcId > 0 && info.srcId !== PLAYPOD_SRC_ID && info.serviceType > 0;
              if (hasNative) {
                nativeServiceActive = true;
                return info;
              }
              if (S.active && S.status) return makePlayInfo(S.status);
              return info;
            }, function () {
              return (S.active && S.status) ? makePlayInfo(S.status) : { result: -1 };
            });
          };
        } catch (e) {}
      }

      if (typeof media.ValidServiceType === 'function') {
        realValidService = media.ValidServiceType.bind(media);
        try {
          media.ValidServiceType = function (a) {
            if (S.active && !nativeServiceActive && a && a.serviceType === PLAYPOD_SERVICE) {
              return Promise.resolve({ result: 0, valid: true });
            }
            return realValidService.apply(null, arguments);
          };
        } catch (e) {}
      }

      if (typeof media.IsMediaPlaying === 'function') {
        realIsPlaying = media.IsMediaPlaying.bind(media);
        try {
          media.IsMediaPlaying = function () {
            return Promise.resolve(realIsPlaying.apply(null, arguments)).then(function (r) {
              if (!nativeServiceActive && S.active && S.status) {
                var playing = S.status.state === 'playing';
                return (r && typeof r === 'object') ? Object.assign({}, r, { isPlaying: playing, result: 0 }) : playing;
              }
              return r;
            });
          };
        } catch (e) {}
      }

      if (typeof media.GetMediaTime === 'function') {
        realGetTime = media.GetMediaTime.bind(media);
        try {
          media.GetMediaTime = function () {
            if (S.active && !nativeServiceActive && S.status) {
              return Promise.resolve({ result: 0, time: Number(S.status.pos) || 0, progressMs: Number(S.status.pos) || 0, durationMs: Number(S.status.dur) || 0 });
            }
            return realGetTime.apply(null, arguments);
          };
        } catch (e) {}
      }

      if (typeof media.GetServiceCapabilities === 'function') {
        realGetCapabilities = media.GetServiceCapabilities.bind(media);
        try {
          media.GetServiceCapabilities = function (a) {
            if (S.active && !nativeServiceActive && S.status && (!a || a.serviceType === PLAYPOD_SERVICE || a.serviceType === 0)) {
              var isAir = S.status.source === 'airplay';
              return Promise.resolve({
                result: 0,
                srcId: PLAYPOD_SRC_ID,
                serviceType: PLAYPOD_SERVICE,
                capabilities: {
                  autoPlayCapability: 0,
                  loopModeCapability: isAir ? 0 : 2,
                  durationCapability: (Number(S.status.dur) || 0) > 0 ? 2 : 0,
                  seekCapability: (!isAir && (Number(S.status.dur) || 0) > 0) ? 1 : 0,
                  playbackRateCapability: 0,
                  getStartDateCapability: 0,
                  isLiveStreamingCapability: 0,
                  shuffleCapability: isAir ? 0 : 2,
                  nextCapability: isAir ? 0 : 1,
                  previousCapability: isAir ? 0 : 1
                }
              });
            }
            return realGetCapabilities.apply(null, arguments);
          };
        } catch (e) {}
      }

      if (typeof media.PlayerCommand === 'function') {
        realPlayerCommand = media.PlayerCommand.bind(media);
        try {
          media.PlayerCommand = function (a) {
            if (!S.active || nativeServiceActive) return realPlayerCommand.apply(null, arguments);
            var c = a && a.command, pc = media.PlayerCommands || {};
            log('CC PlayerCommand=' + String(c));
            if (c === pc.playCommand) return cmd('play').then(function () { return { result: 0 }; });
            if (c === pc.pauseCommand) return cmd('pause').then(function () { return { result: 0 }; });
            if (c === pc.toggleCommand) return cmd('toggle').then(function () { return { result: 0 }; });
            if (c === pc.stopCommand) return cmd('pause').then(function () { return { result: 0 }; });
            if (c === pc.nextCommand) return cmd('next').then(function () { return { result: 0 }; });
            if (c === pc.previousCommand) return cmd('previous').then(function () { return { result: 0 }; });
            if (c === pc.shuffleOnCommand) return setShuffle(true);
            if (c === pc.shuffleOffCommand) return setShuffle(false);
            if (c === pc.repeatOffCommand) return cmd('repeat', 0).then(function () { return { result: 0 }; });
            if (c === pc.repeatOnCommand) return cmd('repeat', 1).then(function () { return { result: 0 }; });
            if (c === pc.repeatOneCommand) return cmd('repeat', 2).then(function () { return { result: 0 }; });
            return realPlayerCommand.apply(null, arguments);
          };
        } catch (e) {}
      }

      if (typeof media.SetMediaTime === 'function') {
        realSetMediaTime = media.SetMediaTime.bind(media);
        try {
          media.SetMediaTime = function (a) {
            if (!S.active || nativeServiceActive || !a) return realSetMediaTime.apply(null, arguments);
            var t = Math.max(0, Math.round(Number(a.time || a.progressMs || 0)));
            return cmd('seek', t).then(function () { return { result: 0, srcId: PLAYPOD_SRC_ID, serviceType: PLAYPOD_SERVICE }; });
          };
        } catch (e) {}
      }

      if (typeof media.SeekMedia === 'function') {
        realSeekMedia = media.SeekMedia.bind(media);
        try {
          media.SeekMedia = function (a) {
            if (!S.active || nativeServiceActive || !a || !S.status) return realSeekMedia.apply(null, arguments);
            var target = Math.max(0, Math.round((Number(S.status.pos) || 0) + (Number(a.offset) || 0)));
            return cmd('seek', target).then(function () { return { result: 0, srcId: PLAYPOD_SRC_ID, serviceType: PLAYPOD_SERVICE }; });
          };
        } catch (e) {}
      }

      if (typeof media.GetMediaVolume === 'function') {
        realGetMediaVolume = media.GetMediaVolume.bind(media);
        try {
          media.GetMediaVolume = function () {
            if (!S.active || nativeServiceActive || !S.status) return realGetMediaVolume.apply(null, arguments);
            var vol = Number(S.status.vol);
            if (isNaN(vol)) vol = 100;
            return Promise.resolve({ result: 0, volume: vol });
          };
        } catch (e) {}
      }

      if (typeof media.SetMediaVolume === 'function') {
        realSetMediaVolume = media.SetMediaVolume.bind(media);
        try {
          media.SetMediaVolume = function (a) {
            if (!S.active || nativeServiceActive) return realSetMediaVolume.apply(null, arguments);
            var v = (a && typeof a === 'object') ? (a.volume !== undefined ? a.volume : a.value) : a;
            if (typeof v === 'number') {
              var pct = v <= 1 ? Math.round(v * 100) : Math.round(v);
              return cmd('volume', Math.max(0, Math.min(100, pct))).then(function () { return { result: 0 }; });
            }
            return realSetMediaVolume.apply(null, arguments);
          };
        } catch (e) {}
      }

      if (typeof media.GetMediaMute === 'function') {
        realGetMediaMute = media.GetMediaMute.bind(media);
        try {
          media.GetMediaMute = function () {
            if (!S.active || nativeServiceActive || !S.status) return realGetMediaMute.apply(null, arguments);
            return Promise.resolve({ result: 0, mute: (Number(S.status.vol) || 0) === 0 });
          };
        } catch (e) {}
      }

      if (typeof media.SetMediaMute === 'function') {
        realSetMediaMute = media.SetMediaMute.bind(media);
        try {
          media.SetMediaMute = function (a) {
            if (!S.active || nativeServiceActive) return realSetMediaMute.apply(null, arguments);
            var muted = !!(a && (a.mute || a.isMuted));
            return cmd('volume', muted ? 0 : 100).then(function () { return { result: 0 }; });
          };
        } catch (e) {}
      }

      return true;
    }

    function watchModules() {
      var m = S.req && S.req.m, c = S.req && S.req.c;
      if (!m || !c) return;
      for (var k in c) {
        if (c[k] && c[k].exports) inspectModule(c[k].exports);
      }
      var loading = [];
      if (NativeLib && NativeLib.StyleSheet && typeof NativeLib.StyleSheet.create === 'function' && !NativeLib.StyleSheet.create.__ppcard) {
        var origCreate = NativeLib.StyleSheet.create;
        NativeLib.StyleSheet.create = function (o) {
          if (o && o.fcMusic && o.connectionStatus && loading.length) loading[loading.length - 1].music = true;
          return origCreate.apply(this, arguments);
        };
        NativeLib.StyleSheet.create.__ppcard = true;
      }
      Object.keys(m).forEach(function (id) {
        var make = m[id];
        if (c[id] || typeof make !== 'function') return;
        m[id] = function (module) {
          var me = { music: false };
          loading.push(me);
          try { var r = make.apply(this, arguments); } finally { loading.pop(); }
          if (module && module.exports) inspectModule(module.exports);
          if (me.music && ReactLib && module && module.exports && typeof module.exports.default === 'function') {
            var Page = module.exports.default;
            module.exports.default = function (props) {
              var now = props && props.connectionStatus;
              if (S.active && !nativeServiceActive && now && now.signedIn === 'no' && now.connected !== 'no') {
                props = Object.assign({}, props, { connectionStatus: Object.assign({}, now, { signedIn: 'yes' }) });
              }
              return ReactLib.createElement(Page, props);
            };
          }
          return r;
        };
      });
    }

    /* ---- push state into Sony's Control Center Mini Player ---- */

    var lastKey = '';
    var lastShuffle = null;
    var lastState = '';
    var lastSub = '';
    var lastPos = -1;

    function pushUpdate(st) {
      if (nativeServiceActive) return;
      var info = makePlayInfo(st);
      var trackKey = (st.id || '') + '|' + (st.title || '') + '|' + (st.artist || '') + '|' + (st.cover || '') + '|' + (st.dur || 0);
      var trackChanged = trackKey !== lastKey;
      var shuffleChanged = lastShuffle !== info.shuffleMode;
      lastShuffle = info.shuffleMode;
      var stateChanged = st.state !== lastState;
      var subChanged = info.additionalAttribute1 !== lastSub;
      lastKey = trackKey;
      lastState = st.state;
      lastSub = info.additionalAttribute1;

      if (miniSvc && (!cardShown || trackChanged || stateChanged || shuffleChanged || subChanged)) {
        try {
          if (realUpdateCard) {
            realUpdateCard.call(miniSvc, info);
          } else if (realUpdateMeta) {
            realUpdateMeta.call(miniSvc, info);
          }
          if (!cardShown) {
            var sets = miniSvc.client && miniSvc.client.actionCardsBySet ? Object.keys(miniSvc.client.actionCardsBySet) : [];
            log('ActionCard pushed: cardMode=' + JSON.stringify(miniSvc.cardMode) + ' sets=' + sets.join(','));
          }
          cardShown = true;
        } catch (e) { log('push MiniSvc err:', String(e)); }
      }

      if (realEmit && basePlayers.length) {
        for (var i = 0; i < basePlayers.length; i++) {
          var bp = basePlayers[i];
          try {
            if (trackChanged) {
              realEmit.call(bp, 'trackChanged', info);
              realEmit.call(bp, 'durationChanged', info);
            }
            if (shuffleChanged) realEmit.call(bp, 'shuffle', info);
            if (stateChanged) {
              realEmit.call(bp, st.state === 'playing' ? 'play' : 'pause', info);
            }
            if (Math.abs((st.pos || 0) - lastPos) >= 500) {
              realEmit.call(bp, 'progress', info);
            }
          } catch (e) {}
        }
      }
      lastPos = st.pos || 0;
      refreshParts();
    }

    function hideCard() {
      if (!cardShown) { refreshParts(); return; }
      cardShown = false;
      lastKey = '';
      lastShuffle = null;
      lastState = '';
      lastSub = '';
      if (miniSvc && realRemoveCard) {
        try { realRemoveCard.call(miniSvc, true); } catch (e) {}
      }
      refreshParts();
    }

    /* ---- adaptive polling loop (400 ms with live lyrics, 800 ms otherwise) ---- */

    var pollBusy = false;
    function schedulePoll() {
      setTimeout(poll, (S.active && S.lyricsOpen) ? 400 : 800);
    }
    function poll() {
      if (pollBusy || !realFetch) { schedulePoll(); return; }
      pollBusy = true;
      api('/card/status', 'GET').then(function (r) {
        if (!r.ok) return null;
        return r.json();
      }).then(function (st) {
        pollBusy = false;
        if (st) {
          S.status = st;
          var nowActive = isPlayPodActive(st);
          var wasActive = S.active;
          S.active = nowActive;
          if (nowActive) {
            if (!wasActive) log('PlayPod active:', st.state, st.source, st.title || '(untitled)', 'miniSvc=' + (!!miniSvc));
            pushUpdate(st);
          } else if (wasActive) {
            log('PlayPod stopped; withdrawing card');
            hideCard();
          }
        }
        schedulePoll();
      }, function () {
        pollBusy = false;
        if (S.active) {
          S.active = false;
          hideCard();
        }
        schedulePoll();
      });
    }

    /* ---- bootstrap ---- */

    catchRequire(function () {
      findCore();
      watchModules();
      var hooked = hookMediaModule();
      log('PlayPod CC v8 ready, media=' + hooked + ' react=' + (!!ReactLib) + ' native=' + (!!NativeLib));
      setTimeout(poll, 500);
    });
  }
})(typeof globalThis !== 'undefined' ? globalThis : this);
