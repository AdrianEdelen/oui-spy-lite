// TALK, push to talk over the OUI-SPY Mesh from this phone or this Mac (the firmware's talk.cpp).
// The board does the radio: a Recon or an OUI SPY on Bluetooth or USB (an OUI SPY has no
// microphone: it listens, and talks with the app's). The app:
//   hears  every over the board hears (link packets type 0x31, a = 1) and, with Hear the board's
//          mic on, the board's own microphone (a = 2: the board as a microphone, never on the
//          air), live on the phone's or the Mac's speaker (talk_audio.dart) through a small
//          jitter buffer ([TalkJitter], about two frames); each over heard is kept as a WAV in
//          Talk's folder (talk/, talk_dir.dart) with who talked, when, for how long and how strong
//          (the newest [Talk.keep])
//   talks  with this phone's or this Mac's microphone: `talk pttapp on`, then one `talk up
//          <base64 body>` every 40 ms (cut into 320-sample frames, levelled and encoded here with
//          a running ADPCM state), END on the last, `talk pttapp off`; or with the board's own
//          (`talk ptt on|off`, a Recon's)
//   shows  who has the floor, from the TALKST lines the board prints on every change while the
//          app's lease is on (`talk app <s> [mic]`, asked again every few seconds while a talk
//          view is open), and the walkie's frequency
// One side talks at a time: a press while another talks is BUSY (refused) until let go. While the
// app's own microphone is on the air nothing plays here (no echo back into it). The board's piezo
// never plays voice: `talk chirp on|off` has it chirp when voice comes in, or not.
//
// Lines read here (recon_ctl.dart passes them on):
//   TALKST {state: idle|tx|rx|busy, refused, peer, src: dev|app, ch, mhz}   on every change
//   TALK {state, refused, peer, ...}   the answer to `talk`
//   OK talk ... and ERR talk ...       the replies to the talk verbs
// Packets read here (usb_link.dart ConsoleDemux.onVoice), only while the lease is on: A5 5A 31 a b
// len payload crc16, the payload the talker's node id (3 bytes; the board's own for a = 2), the
// rssi (i8 dBm as its radio heard it, 0 unknown), the channel it came on (u8, 0 unknown), then
// the talk body (talk_codec.dart).
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter/foundation.dart';
import 'package:flutter/widgets.dart' show AppLifecycleState, WidgetsBinding;
import 'package:opus_codec/opus_codec.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'blue_modes.dart';
import 'mic_live.dart' show micCrc16;
import 'steady.dart';
import 'talk_audio.dart';
import 'talk_chat.dart' show TalkChat;
import 'talk_codec.dart';
import 'talk_dir.dart';

// ------------------------------------------------------------ the jitter buffer

/// What the jitter buffer gives the player next ([TalkJitter.get]).
enum JbOut {
  /// Nothing now: still filling, or the next frame is on its way.
  wait,

  /// A frame's samples.
  audio,

  /// A frame missed (a later one is in, and the player can wait no longer): its time in silence.
  lost,

  /// The over is done: its END played, or nothing came for [TalkJitter.timeoutMs].
  end,
}

/// One over's frames in by their number, out in order at the player's pace (talk_core.c's
/// talk_jb, with the app's own numbers). It starts once [startFrames] are in, or [startMs] after
/// the first came; a lost frame is silence, one that comes after its turn is dropped; the over
/// ends on its END, or after [timeoutMs] with nothing. The player asks for the next frame whenever
/// it has room for one ([Talk.aheadMs] queued at most: about two frames) and says how much it
/// still has queued: a missing frame is given up only when that has nearly run out, and when it
/// has run out with nothing in, the buffer fills again as at the start before it goes on. The
/// delay stays near what the player queues: more than [keep] frames waiting, the oldest go; and
/// when frames have waited longer than they needed all through [shedMs] (a burst after a stall),
/// one goes, so the delay comes back down.
class TalkJitter {
  TalkJitter({this.startFrames = 2, this.startMs = 100, this.timeoutMs = 500, this.keep = 3, this.ahead = 16, this.lossMs = 15, this.shedMs = 1000, this.rate = talkAudioRate})
    : frameN = rate * talkFrameMs ~/ 1000;
  final int startFrames, startMs, timeoutMs, keep, ahead, lossMs, shedMs;

  /// Its samples' rate: the app's speaker's (16 kHz).
  final int rate;

  /// An over is in it.
  bool on = false;

  /// Its frames are going out (false while it fills, at the start and after running dry).
  bool playing = false;
  bool endSeen = false;
  bool timedOut = false;

  /// The next number to go out, one past the highest in, and the END's.
  int next = 0, top = 0, endSeq = 0;

  /// When its first and its newest frame came (ms).
  int firstMs = 0, lastMs = 0;
  int _fillFrom = 0; // when it began to fill (its first frame, or when it ran dry)

  // this over's counts
  int frames = 0, lost = 0, late = 0, dups = 0, trimmed = 0, under = 0;

  /// A whole frame's samples, as they came (a lost frame's silence is this long).
  int frameN;

  final _slots = <int, Int16List>{};
  int _minHeld = 0, _heldFrom = 0;

  /// The last frame that went out: a lost one after it is made from it (talkConceal), [_run] the
  /// lost in a row since, [_phase] where in its pitch period the last stand-in stopped.
  Int16List? _good;
  int _run = 0, _phase = 0;

  /// [a] less [b], u16 numbers that wrap.
  static int d16(int a, int b) => ((a - b + 0x8000) & 0xFFFF) - 0x8000;
  static int _inc(int s) => (s + 1) & 0xFFFF;

  void reset() {
    on = playing = endSeen = timedOut = false;
    next = top = endSeq = 0;
    firstMs = lastMs = _fillFrom = 0;
    frames = lost = late = dups = trimmed = under = 0;
    frameN = rate * talkFrameMs ~/ 1000;
    _slots.clear();
    _good = null;
    _run = _phase = 0;
  }

  /// A new over; its first frame came [now].
  void start(int now) {
    reset();
    on = true;
    firstMs = lastMs = _fillFrom = now;
  }

  /// Frames from the next to go out to the newest in (the missing ones counted).
  int get depth => on && frames > 0 ? math.max(0, d16(top, next)) : 0;

  /// Frames held, waiting to go out.
  int get held => _slots.length;

  /// A frame of the over in: [pcm] its samples (none for an END with none). 0 kept, -1 a copy or
  /// too late, -2 too far ahead (the ones before it given up).
  int put(int seq, bool end, Int16List pcm, int now) {
    if (!on) return -1;
    var ret = 0;
    if (frames == 0 && !playing) next = top = seq; // the first heard: the over starts here for us
    final d = d16(seq, next);
    if (d < 0) {
      late++;
      return -1;
    }
    if (d >= ahead) {
      // too far ahead to wait for the ones before it: they are given up
      final nn = (seq - (ahead - 1)) & 0xFFFF;
      while (next != nn) {
        _slots.remove(next);
        next = _inc(next);
        lost++;
      }
      ret = -2;
    }
    if (_slots.containsKey(seq)) {
      dups++;
      return -1;
    }
    _slots[seq] = pcm;
    if (pcm.isNotEmpty && !end) frameN = pcm.length;
    if (d16(_inc(seq), top) > 0) top = _inc(seq);
    if (end) {
      endSeen = true;
      endSeq = seq;
    }
    lastMs = now;
    frames++;
    return ret;
  }

  (JbOut, Int16List?) _end({bool timeout = false}) {
    if (timeout) timedOut = true;
    on = false;
    return (JbOut.end, null);
  }

  /// What goes out next, with [queuedMs] still queued at the player.
  (JbOut, Int16List?) get(int now, {int queuedMs = 0}) {
    if (!on) return (JbOut.end, null);
    if (endSeen && d16(next, endSeq) > 0) return _end();
    if (!playing) {
      final waiting = depth;
      if (waiting == 0) {
        if (now - (frames == 0 ? firstMs : lastMs) > timeoutMs) return _end(timeout: true);
        return (JbOut.wait, null);
      }
      if (waiting < startFrames && !endSeen && now - _fillFrom < startMs) return (JbOut.wait, null);
      playing = true;
      _minHeld = 1 << 30;
      _heldFrom = now;
    }
    while (d16(top, next) > keep) {
      // fallen behind: the oldest go
      _slots.remove(next);
      next = _inc(next);
      trimmed++;
    }
    if (endSeen && d16(next, endSeq) > 0) return _end();
    final pcm = _slots.remove(next);
    if (pcm != null) {
      next = _inc(next);
      _shed(now);
      if (pcm.isNotEmpty) {
        _good = pcm;
        _run = _phase = 0;
      }
      return (JbOut.audio, pcm);
    }
    if (d16(top, next) > 0) {
      // a later one is in: this one is lost, once the player can wait no longer. Its time is
      // filled by its stand-in (the last frame's pitch, fading), not a hole of silence.
      if (queuedMs > lossMs) return (JbOut.wait, null);
      next = _inc(next);
      lost++;
      _run++;
      final (c, ph) = talkConceal(_good ?? Int16List(0), frameN, _run, _phase, rate: rate);
      _phase = ph;
      return (JbOut.lost, c);
    }
    if (now - lastMs > timeoutMs) return _end(timeout: true); // the talker went quiet without an END
    if (queuedMs <= 0) {
      // ran dry: it fills again before it goes on, so the next frames have their time again
      playing = false;
      _fillFrom = now;
      under++;
    }
    return (JbOut.wait, null);
  }

  /// Frames held all through the last [shedMs] after each went out: the delay is longer than it
  /// needs to be, and one goes.
  void _shed(int now) {
    _minHeld = math.min(_minHeld, _slots.length);
    if (now - _heldFrom < shedMs) return;
    if (_minHeld >= 1) {
      _slots.remove(next);
      next = _inc(next);
      trimmed++;
    }
    _minHeld = 1 << 30;
    _heldFrom = now;
  }
}

// ------------------------------------------------------------ what is kept

/// One over heard, kept as a WAV (talk/[file] in the app's documents folder).
class TalkOver {
  TalkOver({required this.file, required this.id, required this.t, required this.secs, this.rssi = 0, this.ch = 0});
  final String file;

  /// Who talked: their node id.
  final String id;

  /// When it began (wall clock, s).
  final double t;
  final double secs;

  /// The mean rssi of its frames, dBm (0: unknown).
  final int rssi;

  /// The 2.4 GHz channel it came on (0: unknown).
  final int ch;

  Map<String, dynamic> toJson() => {'file': file, 'id': id, 't': t, 'secs': double.parse(secs.toStringAsFixed(2)), 'rssi': rssi, 'ch': ch};

  static TalkOver? fromJson(Object? j) {
    if (j is! Map || j['file'] is! String || j['t'] is! num) return null;
    return TalkOver(
      file: j['file'] as String,
      id: '${j['id'] ?? ''}',
      t: (j['t'] as num).toDouble(),
      secs: (j['secs'] as num?)?.toDouble() ?? 0,
      rssi: (j['rssi'] as num?)?.toInt() ?? 0,
      ch: (j['ch'] as num?)?.toInt() ?? 0,
    );
  }
}

/// A frame heard over the air: how strong, on which channel, when (ms, [Talk.ms]'s clock).
class TalkSig {
  const TalkSig(this.rssi, this.ch, this.at);
  final int rssi, ch, at;
}

/// The microphone a press talks with: this phone's or this Mac's, or the board's own.
enum TalkMic { app, board }

/// The over heard now: its jitter buffer, and (an over on the air) what is kept of it.
class _Rx {
  _Rx(this.kind, this.id, this.sess, this.t, this.jb, {this.conv});
  final int kind, sess;
  final String id;
  final double t;
  final TalkJitter jb;

  /// The conversation it is in ([TalkFrame.conv]); null the fleet's.
  final String? conv;
  String get key => '$kind/$id/$sess';

  /// Its 8 kHz voice doubled for the speaker (ADPCM) and the number of the frame that follows on
  /// from the last doubled, or its Opus decoder (made with its first Opus frame) and the number of
  /// the frame it decodes next.
  final up = TalkUp2();
  int? upNext;
  OpusVoiceDecoder? opus;
  int? opusNext;

  /// An ADPCM frame's samples doubled to 16 kHz: on from the one before when it follows it, else
  /// started as if the voice had held at its first sample (one lost before it, or out of turn).
  Int16List up16(TalkFrame f) {
    if (f.samples == 0) return Int16List(0);
    final pcm8 = f.decode();
    if (upNext != f.seq) up.prime(pcm8[0]);
    upNext = (f.seq + 1) & 0xFFFF;
    return up.run(pcm8);
  }
  final frames = <int, Int16List>{}; // by number from the first heard
  int? first;

  /// How the frames came (a debug build prints it when the over is done): the gaps between them.
  int _lastArr = 0, maxGap = 0, gaps60 = 0;
  void arrived(int now) {
    if (_lastArr != 0) {
      final g = now - _lastArr;
      if (g > maxGap) maxGap = g;
      if (g > 60) gaps60++;
    }
    _lastArr = now;
  }
  int samples = 0, rssiSum = 0, rssiN = 0, ch = 0;

  void keep(int seq, Int16List pcm, int rssi, int chan) {
    first ??= seq;
    if (pcm.isEmpty || samples >= Talk.maxOverS * talkAudioRate) return;
    final k = TalkJitter.d16(seq, first!);
    if (k.abs() > Talk.maxOverS * 1000 ~/ talkFrameMs || frames.containsKey(k)) return;
    frames[k] = pcm;
    samples += pcm.length;
    if (rssi != 0) {
      rssiSum += rssi;
      rssiN++;
    }
    if (chan > 0) ch = chan;
  }

  /// What was kept, in order, a missing frame by its stand-in (talkConceal), as it was heard.
  Int16List pcm(int frameN) {
    if (frames.isEmpty) return Int16List(0);
    final ks = frames.keys.toList()..sort();
    var n = 0;
    for (var k = ks.first; k <= ks.last; k++) {
      n += frames[k]?.length ?? frameN;
    }
    final out = Int16List(n);
    var o = 0;
    Int16List? good;
    var run = 0, phase = 0;
    for (var k = ks.first; k <= ks.last; k++) {
      final f = frames[k];
      if (f != null) {
        out.setAll(o, f);
        good = f;
        run = 0;
        phase = 0;
        o += f.length;
      } else {
        // kept as it was heard: a lost frame's stand-in, as the player made it (talkConceal)
        run++;
        final (c, ph) = talkConceal(good ?? Int16List(0), frameN, run, phase, rate: talkAudioRate);
        phase = ph;
        out.setAll(o, c);
        o += frameN;
      }
    }
    return out;
  }
}

// ------------------------------------------------------------ TALK

class Talk extends ChangeNotifier {
  Talk._();
  static final I = Talk._();

  /// The lease asked for (s) and how often it is asked again (s): the board stops streaming by
  /// itself once it lapses (the app gone, the link down).
  static const leaseS = 10, renewS = 4;

  /// Overs kept, newest first.
  static const keep = 100;

  /// What the player keeps queued at the speaker at most (ms): about two frames.
  static const aheadMs = 80;

  /// An over longer than this (s) is kept only so far.
  static const maxOverS = 300;

  /// No answer to the lease this long (s): the board's firmware has no TALK.
  static const silentS = 5;

  static const _prefs = 'talk.prefs.v1', _index = 'overs.json';

  // ------------------------------------------------------------ what it is wired to (a test sets its own)

  /// What the board is asked: quietly, not into the console (the frames go 25 a second).
  Future<bool> Function(String line) ask = (l) => Board.I.local ? Board.I.sendQuiet(l) : Board.I.send(l);
  TalkAudio audio = TalkAudio.I;

  /// [ask], a link that fails mid-line taken as a line not sent.
  Future<bool> _say(String l) async {
    try {
      return await ask(l);
    } catch (_) {
      return false;
    }
  }

  /// The folder the overs are kept in.
  Future<Directory> Function() folder = talkDir; // talk_dir.dart: on Linux the app's own data folder

  /// A clock that only goes forward (ms): the jitter buffer's and the player's.
  int Function() ms = () => _sw.elapsedMilliseconds;
  static final _sw = Stopwatch()..start();

  /// The wall clock (s): when an over began.
  double Function() wall = () => clockNow();

  /// The player's and the lease's timers run by themselves (a test drives [pump] and [renew]).
  @visibleForTesting
  bool timers = true;

  // ------------------------------------------------------------ what can be done

  /// The board here can talk: a Recon or an OUI SPY on the Recon's firmware, on this phone's or
  /// this Mac's Bluetooth or USB (the voice comes only that way), or a board not told apart yet.
  bool get supported => Board.I.attached && Board.I.local && (Board.I.family == BoardFamily.unknown || Board.I.unified);

  /// The board has a microphone: a Recon (an OUI SPY has none).
  bool get boardMic => supported && !Board.I.ouiSpy;

  /// TALK's channel as the board has it set: 0 the mesh's own, else 1 to 11 (the TALK line's freq).
  int freq = 0;

  /// Whether the board seals the voice (TALKST's enc; null until it has said) and with what
  /// (its cipher: "AES-256-GCM", or "none" with no fleet key set).
  bool? sealed;
  String cipher = '';

  /// The seal to show: '' not known yet, 'none' in the clear, else the cipher. A board from before
  /// the cipher was reported says enc alone: TALK has only ever sealed with the mesh's AES-256-GCM.
  String get cipherShown {
    final s = sealed;
    if (s == null) return '';
    if (!s) return 'none';
    return cipher.isNotEmpty && cipher != 'none' ? cipher : 'AES-256-GCM';
  }

  /// The channel can be set: a Recon (its C5 parks on it). An OUI SPY talks on the mesh's only.
  bool get freqSettable => supported && !Board.I.ouiSpy;

  /// Each over heard kept as a WAV clip in talk/ (off unless switched on: then nothing is kept).
  bool keepClips = false;

  /// Voice plays here and this microphone talks: Android, the Mac and Linux.
  bool get here => audio.supported;

  /// The press talks with [mic] when it can, else with the one that can.
  TalkMic get micNow => mic == TalkMic.board && !boardMic ? TalkMic.app : (mic == TalkMic.app && !here && boardMic ? TalkMic.board : mic);

  /// The hold-to-talk button can be pressed.
  bool get canPress => supported && _leasing && (micNow == TalkMic.app ? here : boardMic);

  // ------------------------------------------------------------ the switches (kept)

  /// Voice plays on this phone's or this Mac's speaker.
  bool playHere = true;

  /// The board's microphone streams here too (`talk app <s> mic`): the board as a microphone.
  bool hearBoard = false;

  /// The board's piezo chirps when voice comes in (as it says, once it has).
  bool chirp = true;
  TalkMic mic = TalkMic.app;

  // ------------------------------------------------------------ the board's word

  /// TALKST's state: idle, tx, rx, busy ('' until it has said).
  String state = '';
  bool refused = false;

  /// Who talks to us (rx, busy), or who did last.
  String peer = '';

  /// Whose microphone the over on the air is: dev (the board's) or app (ours).
  String src = '';

  /// The talk channel (2.4 GHz, 1..11) and its frequency, MHz (0: not said yet).
  int ch = 0, mhz = 0;

  /// The channel the newest frame came on (0: none yet).
  int heardCh = 0;

  /// The conversation the over on now is in, as the board says it (TALKST's conv: a node's id,
  /// g and a group's; '' the fleet's).
  String conv = '';

  /// The board talks in conversations (its TALKST says conv): firmware from before cannot.
  bool convVoice = false;

  /// The board carries Opus from the app (its TALK line says opus): this microphone talks Opus to
  /// it, 16 kHz; to one from before, IMA ADPCM at 8 kHz.
  bool boardOpus = false;

  /// The board's last word against a talk verb, or what went wrong here ('' when all is well).
  String note = '';

  /// Asked for the lease a while ago with no word at all: its firmware has no TALK.
  bool silent = false;
  bool _answered = false;

  // ------------------------------------------------------------ live

  /// The newest frame heard over the air (the signal strip lights with it).
  final signal = ValueNotifier<TalkSig?>(null);

  /// The hold-to-talk button is held.
  bool pressed = false;

  /// This microphone's level while it talks, dBFS (-140: none); its own notifier, as it changes
  /// with every chunk the microphone sends.
  final micDb = ValueNotifier<double>(-140);

  /// The over heard now: who (their node id) and which (1 over the air, 2 the board's microphone).
  String get rxId => _rx?.id ?? '';
  int get rxKind => _rx?.kind ?? 0;

  /// The over playing now has started to play (its first frame went out).
  bool get rxPlaying => _rx?.jb.playing ?? false;

  /// The recordings, newest first.
  final overs = <TalkOver>[];

  /// The recording playing now.
  TalkOver? playing;

  /// The voice message playing now (its tag: the message's key), or null.
  String? playingClip;

  /// TALK has the speaker on now (voice to play here, a recording playing): the motion tracker's
  /// sound keeps quiet meanwhile and leaves the speaker to it (tracker_sound.dart).
  bool get speakerOn => _outOn;

  /// The conversation of the over heard now (null: the fleet's, or none).
  String? get rxConv => _rx?.conv;

  /// The conversation the press held now talks in (null: none held, or the fleet's), and the one
  /// the last press did (what the board said against it, [note], is that one's).
  String? get pressConv => pressed ? _pressConv : null;
  String? lastConv;

  /// Why a press cannot be (a greyed button pressed), said as the board's word would be, for [conv].
  void say(String why, {String? conv}) {
    note = why;
    lastConv = conv;
    notifyListeners();
  }

  // counts, for the view's small print
  int bad = 0, txSent = 0, txDropped = 0;

  _Rx? _rx;
  String _doneKey = '';
  int _doneAt = 0;
  double _until = 0; // when what went to the speaker has played (ms)
  bool _outOn = false;
  Timer? _tick;
  Int16List? _pb; // the recording playing
  int _pbPos = 0;

  int _viewers = 0, _fleetViewers = 0;
  bool _leasing = false;

  /// The app is in front: a conversation's over plays live only then (else it is kept for its
  /// thread). A test sets its own.
  bool Function() foreground = () {
    final s = WidgetsBinding.instance.lifecycleState;
    return s == null || s == AppLifecycleState.resumed || s == AppLifecycleState.inactive;
  };
  bool _wasSupported = false;
  Timer? _leaseT, _silentT;
  bool _loaded = false;

  // ------------------------------------------------------------ start

  Future<void> load() async {
    if (_loaded) return;
    _loaded = true;
    try {
      final p = await SharedPreferences.getInstance();
      final j = jsonDecode(p.getString(_prefs) ?? '{}');
      if (j is Map) {
        playHere = j['play'] != false;
        hearBoard = j['board'] == true;
        chirp = j['chirp'] != false;
        keepClips = j['keep'] == true;
        mic = j['mic'] == 'board' ? TalkMic.board : TalkMic.app;
      }
    } catch (_) {}
    await _loadOvers();
    Board.I.ctl.onTalk = line;
    _wasSupported = supported;
    Board.I.addListener(_onBoard);
    notifyListeners();
  }

  Future<void> _savePrefs() async {
    try {
      final p = await SharedPreferences.getInstance();
      await p.setString(_prefs, jsonEncode({'play': playHere, 'board': hearBoard, 'chirp': chirp, 'keep': keepClips, 'mic': mic.name}));
    } catch (_) {}
  }

  Future<void> _loadOvers() async {
    try {
      final d = await folder();
      final f = File('${d.path}/$_index');
      if (!await f.exists()) return;
      final l = jsonDecode(await f.readAsString());
      if (l is! List) return;
      // what is listed and still there (a file deleted by hand drops out)
      final kept = <TalkOver>[];
      for (final j in l) {
        final o = TalkOver.fromJson(j);
        if (o != null && File('${d.path}/${o.file}').existsSync()) kept.add(o);
      }
      overs
        ..clear()
        ..addAll(kept);
    } catch (_) {}
  }

  Future<void> _saveOvers() async {
    try {
      final d = await folder();
      await d.create(recursive: true);
      final f = File('${d.path}/$_index'), tmp = File('${f.path}.tmp');
      await tmp.writeAsString(jsonEncode([for (final o in overs) o.toJson()]), flush: true);
      await tmp.rename(f.path);
    } catch (_) {}
  }

  // ------------------------------------------------------------ the lease

  /// A talk view came on screen ([on]) or went: while one shows, the board streams its voice here.
  /// [fleet] false: a conversation's thread (its own overs come whatever shows; the fleet's play
  /// only on a fleet view, the Talk tab's).
  void view(bool on, {bool fleet = true}) {
    _viewers = math.max(0, _viewers + (on ? 1 : -1));
    if (fleet) _fleetViewers = math.max(0, _fleetViewers + (on ? 1 : -1));
    if (_viewers == 0) _stopPlayback(); // the page left: a recording playing stops with it
    _follow();
  }

  void _onBoard() {
    final s = supported;
    if (s == _wasSupported) return;
    _wasSupported = s;
    if (!s) {
      // the board went (or is one without TALK): what it said goes with it
      state = src = peer = '';
      refused = false;
      ch = mhz = heardCh = 0;
      sealed = null;
      cipher = '';
    }
    _follow();
    notifyListeners();
  }

  /// The lease on while a view shows and the board can talk; off otherwise.
  void _follow() {
    final want = _viewers > 0 && supported;
    if (want == _leasing) return;
    _leasing = want;
    if (want) {
      _answered = silent = false;
      renew();
      unawaited(_say('talk')); // how it stands: the chirp, the channel
      if (timers) {
        _leaseT = Timer.periodic(const Duration(seconds: renewS), (_) => renew());
        _silentT = Timer(const Duration(seconds: silentS), () {
          if (_leasing && !_answered) {
            silent = true;
            notifyListeners();
          }
        });
      }
    } else {
      _leaseT?.cancel();
      _silentT?.cancel();
      _leaseT = _silentT = null;
      if (pressed) _letGo();
      if (Board.I.attached) unawaited(_say('talk app 0'));
      final r = _rx;
      if (r != null) _finish(r);
      // the board says no more of who has the floor: what it said last is not shown as now
      // (its channel and frequency stay: the walkie's, until it says another)
      state = src = '';
      refused = false;
    }
    _output();
    notifyListeners();
  }

  /// The lease asked for again (every [renewS] while it is on).
  void renew() {
    if (!_leasing) return;
    unawaited(_say('talk app $leaseS${hearBoard && boardMic ? ' mic' : ''}'));
  }

  // ------------------------------------------------------------ the switches

  Future<void> setPlayHere(bool on) async {
    playHere = on;
    _output();
    notifyListeners();
    await _savePrefs();
  }

  Future<void> setHearBoard(bool on) async {
    hearBoard = on;
    renew(); // the board's microphone on or off at once
    notifyListeners();
    await _savePrefs();
  }

  Future<void> setChirp(bool on) async {
    chirp = on;
    if (supported) unawaited(_say('talk chirp ${on ? 'on' : 'off'}'));
    notifyListeners();
    await _savePrefs();
  }

  Future<void> setKeepClips(bool on) async {
    keepClips = on;
    notifyListeners();
    await _savePrefs();
  }

  /// TALK's channel: [f] 0 the mesh's own, else 1 to 11 (a Recon's C5 parks there, the S3 stays
  /// the mesh's). The board's TALKST then says the channel and the MHz it took.
  Future<void> setFreq(int f) async {
    if (f < 0 || f > 11 || (f != 0 && !freqSettable)) return;
    freq = f;
    notifyListeners();
    await _say('talk freq ${f == 0 ? 'mesh' : f}');
    await _say('talk');
  }

  Future<void> setMic(TalkMic m) async {
    if (pressed) return;
    mic = m;
    notifyListeners();
    await _savePrefs();
  }

  // ------------------------------------------------------------ the board's lines

  /// A TALKST or TALK line, or a reply to a talk verb (recon_ctl.dart), at [t] (wall clock, s).
  void line(String l, double t) {
    _answered = true;
    silent = false;
    if (l.startsWith('TALKST ') || l.startsWith('TALK ')) {
      Map<String, dynamic> j;
      try {
        j = (jsonDecode(l.substring(l.indexOf(' ') + 1)) as Map).cast<String, dynamic>();
      } catch (_) {
        return;
      }
      if (j['state'] is String) state = j['state'] as String;
      if (j.containsKey('refused')) refused = j['refused'] == 1 || j['refused'] == true;
      if (j['peer'] is String) peer = (j['peer'] as String).toUpperCase();
      if (j['src'] is String) src = j['src'] as String;
      final c = j['ch'], m = j['mhz'];
      if (c is num && c > 0) ch = c.toInt();
      mhz = m is num && m > 0 ? m.toInt() : (ch > 0 ? talkMhz(ch) : mhz);
      if (j['chirp'] is num || j['chirp'] is bool) chirp = j['chirp'] == 1 || j['chirp'] == true;
      if (j['freq'] is num) freq = (j['freq'] as num).toInt();
      if (j.containsKey('enc')) sealed = j['enc'] == 1 || j['enc'] == true;
      if (j['cipher'] is String) cipher = j['cipher'] as String;
      if (j.containsKey('opus')) boardOpus = j['opus'] == 1 || j['opus'] == true;
      if (j.containsKey('conv')) {
        convVoice = true; // (firmware from before conversations' voice never says it)
        conv = j['conv'] is String ? j['conv'] as String : '';
      }
      if (pressed && state == 'tx') _onAir = true; // this press's over went out
      if (kDebugMode && l.startsWith('TALK ')) debugPrint('talk: board ${l.length > 600 ? l.substring(0, 600) : l}');
      // refused while this microphone was to go out: nothing more goes until it is let go
      if (refused && pressed) _txq.removeWhere((q) => q.startsWith('talk up '));
      notifyListeners();
      return;
    }
    if (l.startsWith('ERR')) {
      final pq = RegExp(r'([0-9A-Fa-f]{6}) did not answer for a post-quantum key').firstMatch(l);
      note = l.startsWith('ERR usage: talk')
          ? "The board did not take that: its firmware's TALK is older than this app's"
          : pq != null
          // (nothing ever goes under less than a post-quantum key)
          ? "${pq.group(1)!.toUpperCase()}'s board did not answer for a post-quantum key: out of range, or firmware from before post-quantum keys. Nothing you say goes to it until it answers."
          : l.replaceFirst(RegExp(r'^ERR\s*'), '');
      notifyListeners();
    } else if (l.startsWith('OK talk ptt') || l.startsWith('OK talk pttapp')) {
      if (note.isNotEmpty) {
        note = '';
        notifyListeners();
      }
    }
  }

  // ------------------------------------------------------------ heard

  /// A voice packet from the board (A5 5A, type 0x31): checked, then heard.
  void packet(List<int> p) {
    if (p.length < 8 || p[0] != 0xA5 || p[1] != 0x5A || p[2] != 0x31) return;
    final len = p[5];
    if (p.length != 8 + len || len < 5 + talkHdrLen || micCrc16(p, 2, 4 + len) != (p[6 + len] | p[7 + len] << 8)) {
      bad++;
      return;
    }
    final id = [for (var i = 6; i < 9; i++) p[i].toRadixString(16).padLeft(2, '0')].join().toUpperCase();
    final rssi = p[9] > 127 ? p[9] - 256 : p[9];
    final f = TalkFrame.parse(p, from: 11, n: len - 5, maxData: talkLinkDataMax);
    if (f == null) {
      bad++;
      return;
    }
    if (f.codec != talkCodecAdpcm && f.codec != talkCodecOpus) return; // the airtime test's filler
    heard(p[3], id, rssi, p[10], f);
  }

  /// A frame from [id] ([kind] 1 over the air, 2 the board's own microphone).
  @visibleForTesting
  void heard(int kind, String id, int rssi, int chan, TalkFrame f) {
    if (kind != 1 && kind != 2) return;
    // a conversation's over is this device's own to hear (the board sends it whatever shows here);
    // the fleet's and the board's microphone only while asked for, on a fleet view
    final cv = kind == 1 ? f.conv(id) : null;
    if (cv == null && (!_leasing || _fleetViewers == 0)) return; // (one straggling after the view closed)
    final now = ms();
    if (kind == 1) {
      signal.value = TalkSig(rssi, chan, now);
      if (chan > 0) heardCh = chan;
    }
    if (_txOn && !refused) return; // this microphone on the air: nothing plays (half duplex)
    if (kind == 2 && playing != null) return; // a recording playing: the board's microphone waits
    var r = _rx;
    final key = '$kind/$id/${f.sess}';
    if (r == null || r.key != key) {
      // a straggler of the over on the air just done (its END sent again): not a new one
      if (kind == 1 && key == _doneKey && now - _doneAt < 3000) return;
      if (f.end && f.samples == 0) return; // an over that is only its END: nothing to play
      if (r != null) {
        if (r.kind == 1 && kind == 2) return; // an over on the air first: the board's microphone waits
        _finish(r); // another over: the one before is done (its END lost)
      }
      r = _rx = _Rx(kind, id, f.sess, wall(), TalkJitter()..start(now), conv: cv);
      if (kind == 1) _stopPlayback(); // voice on the air before a recording
      _output();
      notifyListeners();
    }
    final keepIt = kind == 1 && (keepClips || r.conv != null); // (a conversation's: for its thread)
    if (f.codec == talkCodecOpus) {
      if (!_opusIn(r, f, now, keepIt ? rssi : null, chan)) return;
    } else {
      final pcm = r.up16(f); // 8 kHz, doubled for the speaker
      r.jb.put(f.seq, f.end, pcm, now);
      if (keepIt) r.keep(f.seq, pcm, rssi, chan);
    }
    r.arrived(now);
    _run();
    pump();
  }

  /// An Opus frame of [r], decoded in order: a frame missing before it is recovered from the
  /// redundancy it carries (the one just before), or the decoder's stand-in (two at most); one
  /// that comes after its turn was already made so, and goes. False when it cannot be decoded here.
  bool _opusIn(_Rx r, TalkFrame f, int now, int? keepRssi, int chan) {
    try {
      final d = r.opus ??= OpusVoiceDecoder();
      final next = r.opusNext ?? f.seq;
      final gap = TalkJitter.d16(f.seq, next);
      if (gap < 0) return true; // late: its turn was taken
      for (var k = 0; k < gap; k++) {
        final seq = (next + k) & 0xFFFF;
        final Int16List pcm;
        if (k == gap - 1 && f.data.isNotEmpty) {
          pcm = d.decode(f.data, fec: true);
        } else if (k < 2) {
          pcm = d.decode(null);
        } else {
          continue; // a long gap: the decoder's stand-in has faded out by now
        }
        r.jb.put(seq, false, pcm, now);
        if (keepRssi != null) r.keep(seq, pcm, keepRssi, chan);
      }
      final pcm = f.data.isNotEmpty ? d.decode(f.data) : Int16List(0);
      r.opusNext = (f.seq + 1) & 0xFFFF;
      r.jb.put(f.seq, f.end, pcm, now);
      if (keepRssi != null) r.keep(f.seq, pcm, keepRssi, chan);
      return true;
    } catch (e) {
      if (kDebugMode) debugPrint('talk: an Opus frame not decoded: $e');
      return false;
    }
  }

  /// The over heard is done: kept (one over the air), and its stragglers known for what they are.
  void _finish(_Rx r) {
    if (!identical(r, _rx)) return;
    _rx = null;
    r.opus?.dispose();
    r.opus = null;
    _doneKey = r.key;
    _doneAt = ms();
    if (r.kind == 1 && r.samples > 0) {
      final cv = r.conv;
      if (cv != null) {
        // a voice message in its thread, its sound kept there (and gone with its timer)
        unawaited(TalkChat.I.voiceIn(conv: cv, from: r.id, mine: false, t: r.t, pcm: r.pcm(r.jb.frameN), sess: r.sess));
      } else {
        unawaited(_keep(r));
      }
    }
    if (kDebugMode) {
      final j = r.jb;
      debugPrint('talk: over ${r.id}/${r.sess}: ${j.frames} frames, lost ${j.lost}, late ${j.late}, copies ${j.dups}, '
          'trimmed ${j.trimmed}, ran dry ${j.under}; arrivals: gaps over 60 ms ${r.gaps60}, longest ${r.maxGap} ms');
      unawaited(_say('talk')); // the board's own counts after it (its packets to the app, dropped or not)
    }
    _output();
    notifyListeners();
  }

  Future<void> _keep(_Rx r) async {
    final pcm = r.pcm(r.jb.frameN);
    if (pcm.isEmpty) return;
    final at = DateTime.fromMillisecondsSinceEpoch((r.t * 1000).round());
    String two(int v) => v.toString().padLeft(2, '0');
    final base = '${at.year}${two(at.month)}${two(at.day)}-${two(at.hour)}${two(at.minute)}${two(at.second)}-${r.id.isEmpty ? 'talk' : r.id}-${r.sess}';
    var name = '$base.wav';
    try {
      final d = await folder();
      await d.create(recursive: true);
      for (var k = 2; await File('${d.path}/$name').exists(); k++) {
        name = '$base-$k.wav'; // the same talker and over number in the same second: kept apart
      }
      await File('${d.path}/$name').writeAsBytes(talkWav(pcm, rate: talkAudioRate), flush: true);
    } catch (_) {
      return;
    }
    overs.insert(0, TalkOver(file: name, id: r.id, t: r.t, secs: pcm.length / talkAudioRate, rssi: r.rssiN > 0 ? (r.rssiSum / r.rssiN).round() : 0, ch: r.ch));
    while (overs.length > keep) {
      await _deleteFile(overs.removeLast());
    }
    await _saveOvers();
    notifyListeners();
  }

  Future<void> _deleteFile(TalkOver o) async {
    try {
      final f = File('${(await folder()).path}/${o.file}');
      if (await f.exists()) await f.delete();
    } catch (_) {}
  }

  /// Deletes [o] off this phone or this Mac.
  Future<void> forget(TalkOver o) async {
    if (identical(o, playing)) _stopPlayback();
    overs.remove(o);
    await _deleteFile(o);
    await _saveOvers();
    notifyListeners();
  }

  // ------------------------------------------------------------ the speaker

  /// The speaker on while voice is to play here (a lease and Play voice here) or a recording
  /// plays; off otherwise.
  void _output() {
    final conv = _rx?.conv != null && playHere && foreground();
    final want = here && ((_leasing && playHere) || playing != null || playingClip != null || conv);
    if (want == _outOn) return;
    _outOn = want;
    if (want) {
      unawaited(
        audio.playStart().then((ok) {
          if (!ok && _outOn) {
            note = 'The speaker did not start';
            notifyListeners();
          }
        }),
      );
    } else {
      unawaited(audio.playStop());
    }
  }

  void _run() {
    if (timers) _tick ??= Timer.periodic(const Duration(milliseconds: 10), (_) => pump());
  }

  /// The player: what is due goes to the speaker, a frame at a time, never more than [aheadMs]
  /// queued there (a timer runs it every 10 ms while there is anything to play, and each frame in).
  void pump() {
    final now = ms();
    final r = _rx;
    if (r != null) {
      for (var i = 0; i < 8; i++) {
        final queued = math.max(0, (_until - now).ceil());
        if (queued > aheadMs - talkFrameMs) break;
        final (k, pcm) = r.jb.get(now, queuedMs: queued);
        if (k == JbOut.end) {
          _finish(r);
          break;
        }
        if (k == JbOut.wait || pcm == null) break;
        _out(pcm, now, live: true);
      }
    }
    final pb = _pb;
    if (pb != null && _rx == null) {
      while (_until - now <= aheadMs - talkFrameMs && _pbPos < pb.length) {
        final n = math.min(talkAudioFrameN, pb.length - _pbPos);
        _out(Int16List.sublistView(pb, _pbPos, _pbPos + n), now, live: false);
        _pbPos += n;
      }
      if (_pbPos >= pb.length && _until <= now) _stopPlayback();
    }
    if (_rx == null && _pb == null) {
      _tick?.cancel();
      _tick = null;
    }
  }

  void _out(Int16List pcm, int now, {required bool live}) {
    if (pcm.isEmpty) return;
    _until = math.max(_until, now.toDouble()) + pcm.length * 1000 / talkAudioRate;
    if (_outOn && (!live || playHere)) unawaited(audio.play(pcm));
  }

  // ------------------------------------------------------------ the recordings

  /// Plays [o] (an over on the air comes first: none plays while one does).
  Future<void> play(TalkOver o) async {
    final r = _rx;
    if (r?.kind == 1) return;
    if (r != null) _finish(r); // the board's microphone gives way to the recording
    _stopPlayback();
    Int16List? pcm;
    try {
      pcm = _wav16(await File('${(await folder()).path}/${o.file}').readAsBytes());
    } catch (_) {}
    if (pcm == null) {
      note = 'That recording is gone';
      overs.remove(o);
      await _saveOvers();
      notifyListeners();
      return;
    }
    playing = o;
    _pb = pcm;
    _pbPos = 0;
    _output();
    _run();
    pump();
    notifyListeners();
  }

  /// Plays the WAV at [path] (a voice message's clip), tagged [tag] while it plays (an over on the
  /// air comes first: none plays while one does).
  Future<void> playClip(String path, String tag) async {
    final r = _rx;
    if (r?.kind == 1) return;
    if (r != null) _finish(r);
    _stopPlayback();
    Int16List? pcm;
    try {
      pcm = _wav16(await File(path).readAsBytes());
    } catch (_) {}
    if (pcm == null) {
      note = 'That voice message is gone';
      notifyListeners();
      return;
    }
    playingClip = tag;
    _pb = pcm;
    _pbPos = 0;
    _output();
    _run();
    pump();
    notifyListeners();
  }

  /// A WAV's samples for the speaker: an older one's 8 kHz doubled.
  static Int16List? _wav16(Uint8List f) {
    final w = talkWavRead(f);
    if (w == null) return null;
    final (pcm, rate) = w;
    return rate == talkAudioRate ? pcm : (rate * 2 == talkAudioRate ? talkUp2Whole(pcm) : null);
  }

  /// Stops the recording playing.
  void stopPlaying() => _stopPlayback();

  void _stopPlayback() {
    if (playing == null && playingClip == null && _pb == null) return;
    playing = null;
    playingClip = null;
    _pb = null;
    _pbPos = 0;
    _output();
    notifyListeners();
  }

  // ------------------------------------------------------------ talking

  TalkMic? _with; // the microphone this press talks with
  int _press = 0; // this press's number: a permission asked while it was held does not start a later one
  String? _pressConv; // the conversation this press talks in (null the fleet's)
  bool _onAir = false; // the board said this press's over went out (TALKST tx)
  double _pressAt = 0;
  final _txRec = <int>[]; // what this microphone said in a conversation, for its thread
  bool _txOn = false; // this microphone's frames are to go out
  int _txSess = 0, _txSeq = 0;
  var _txSt = AdpcmState();
  var _txLevel = TalkLevel(rate: talkAudioRate);
  var _txDown = TalkDown2(); // to 8 kHz, for ADPCM
  OpusVoiceEncoder? _txOpus; // this over's Opus (the board carries it)
  final _txAcc = <int>[]; // 16 kHz, a frame's worth at a time
  final _txq = <String>[];
  bool _sending = false;
  int _sentAt = -1000;
  Timer? _txT;

  /// The hold-to-talk button down or up. [conv]: a conversation's thread's (a node's id, g and a
  /// group's): the over talks in it, sealed under its own key by the board, and is kept in its
  /// thread as a voice message.
  Future<void> press(bool down, {String? conv}) async {
    if (down == pressed) return;
    if (!down) {
      _letGo();
      notifyListeners();
      return;
    }
    if (!canPress) return;
    final n = ++_press;
    pressed = true;
    _with = micNow;
    _pressConv = conv;
    lastConv = conv;
    _onAir = false;
    _pressAt = wall();
    _txRec.clear();
    note = '';
    refused = false; // a new press: the board says again if it is refused
    notifyListeners();
    if (_with == TalkMic.board) {
      unawaited(_say('talk ptt on${conv == null ? '' : ' $conv'}'));
      return;
    }
    // this phone's or this Mac's microphone: allowed first (asked once, the press let go meanwhile)
    if (!await audio.micPermission(ask: false)) {
      final ok = await audio.micPermission(ask: true);
      if (n == _press && pressed) {
        pressed = false;
        _with = null;
      }
      note = ok ? 'Microphone allowed. Press TALK again.' : 'The microphone is not allowed: allow it in the system settings to talk from here';
      notifyListeners();
      return;
    }
    if (n != _press || !pressed) return; // let go while it was asked
    _txBegin();
  }

  void _txBegin() {
    _txSess = (_txSess + 1) & 0xFF;
    _txSeq = 0;
    _txSt = AdpcmState();
    _txLevel = TalkLevel(rate: talkAudioRate);
    _txDown = TalkDown2();
    _txOpus?.dispose();
    _txOpus = null;
    if (boardOpus && opusAvailable) {
      try {
        _txOpus = OpusVoiceEncoder();
      } catch (_) {} // (ADPCM, then)
    }
    _txAcc.clear();
    _txq.clear();
    _txOn = true;
    final r = _rx;
    if (r != null) _finish(r); // half duplex: what was playing stops here
    _stopPlayback(); // (a recording too: not into the microphone)
    _txq.add('talk pttapp on${_pressConv == null ? '' : ' ${_pressConv!}'}');
    _txSend();
    if (timers) _txT ??= Timer.periodic(const Duration(milliseconds: talkFrameMs), (_) => _txSend());
    final n = _press;
    unawaited(
      audio.micStart(micPcm).then((ok) {
        if (ok || n != _press || !pressed) return;
        note = 'The microphone did not start';
        _letGo();
        notifyListeners();
      }),
    );
  }

  /// The button let go: this microphone's last frame goes with END, then `talk pttapp off` (the
  /// board's: `talk ptt off`).
  void _letGo() {
    if (!pressed) return;
    pressed = false;
    final w = _with;
    _with = null;
    _convDone(w);
    if (w == TalkMic.board) {
      unawaited(_say('talk ptt off'));
      return;
    }
    if (!_txOn) return; // never began (its permission asked)
    _txOn = false;
    micDb.value = -140;
    unawaited(audio.micStop());
    if (refused) {
      _txq.removeWhere((q) => q.startsWith('talk up '));
    } else {
      _frame(_txAcc, end: true);
    }
    _txAcc.clear();
    _txq.add('talk pttapp off');
    _txSend();
  }

  /// A press in a conversation let go: its over (if it went out) a voice message of yours in its
  /// thread, with what this microphone said (the board's: how long, no sound of it here).
  void _convDone(TalkMic? w) {
    final cv = _pressConv;
    _pressConv = null;
    if (cv != null && _onAir && !refused) {
      final self = TalkChat.I.self();
      if (w == TalkMic.board) {
        unawaited(TalkChat.I.voiceIn(conv: cv, from: self, mine: true, t: _pressAt, secs: math.max(0.0, wall() - _pressAt), sess: _txSess));
      } else if (_txRec.isNotEmpty) {
        unawaited(TalkChat.I.voiceIn(conv: cv, from: self, mine: true, t: _pressAt, pcm: Int16List.fromList(_txRec), sess: _txSess));
      }
    }
    _onAir = false;
    _txRec.clear();
  }

  /// This microphone's samples (16 kHz): levelled, cut into frames, each sent as it fills.
  @visibleForTesting
  void micPcm(Int16List pcm) {
    if (!_txOn) return;
    final lv = _txLevel.run(pcm);
    if (_pressConv != null && _txRec.length < maxOverS * talkAudioRate) _txRec.addAll(lv); // (kept for its thread)
    micDb.value = 20 * math.log(math.max(_txLevel.level, 1e-7)) / math.ln10;
    _txAcc.addAll(lv);
    var cut = 0;
    while (_txAcc.length - cut >= talkAudioFrameN) {
      _frame(_txAcc.sublist(cut, cut + talkAudioFrameN), end: false);
      cut += talkAudioFrameN;
    }
    if (cut > 0) _txAcc.removeRange(0, cut);
  }

  /// A frame of this microphone (16 kHz, a whole one but an over's last): Opus to a board that
  /// carries it, else halved to 8 kHz IMA ADPCM.
  void _frame(List<int> pcm16, {required bool end}) {
    final flags = end ? talkFlagEnd : 0;
    Uint8List? body;
    final enc = _txOpus;
    if (enc != null) {
      if (pcm16.isNotEmpty) {
        final whole = Int16List(talkAudioFrameN)..setAll(0, pcm16.take(talkAudioFrameN)); // (the last one filled out with silence)
        try {
          body = TalkFrame(codec: talkCodecOpus, sess: _txSess, seq: _txSeq, flags: flags, data: enc.encode(whole, cap: talkOpusMax)).build();
        } catch (_) {
          body = null;
        }
      } else {
        body = TalkFrame(codec: talkCodecOpus, sess: _txSess, seq: _txSeq, flags: flags).build(); // an END alone
      }
    } else {
      final pcm8 = _txDown.run(Int16List.fromList(pcm16));
      final n = pcm8.length & ~1; // (ADPCM: two a byte)
      final st = _txSt.copy();
      body = TalkFrame(sess: _txSess, seq: _txSeq, flags: flags, st: st, data: adpcmEncode(_txSt, pcm8, n: n)).build();
    }
    if (end) {
      _txOpus?.dispose();
      _txOpus = null;
    }
    _txSeq = (_txSeq + 1) & 0xFFFF;
    if (body == null || (refused && !end)) return; // refused: nothing goes until it is let go
    _txq.add('talk up ${base64Encode(body)}');
    // behind (the link slow): the oldest frames go, so what is said goes out near when it is said
    var frames = _txq.where((q) => q.startsWith('talk up ')).length;
    while (frames > 6) {
      final i = _txq.indexWhere((q) => q.startsWith('talk up '));
      _txq.removeAt(i);
      frames--;
      txDropped++;
    }
    _txSend();
  }

  /// The next line out: a frame about every 40 ms, one line in flight at a time.
  void _txSend() {
    if (_sending) return;
    if (_txq.isEmpty) {
      if (!_txOn) {
        _txT?.cancel();
        _txT = null;
      }
      return;
    }
    final now = ms();
    final frame = _txq.first.startsWith('talk up ');
    if (frame && now - _sentAt < 30 && _txq.length < 3) return; // the next tick sends it
    final l = _txq.removeAt(0);
    if (frame) {
      _sentAt = now;
      txSent++;
    }
    _sending = true;
    _say(l).whenComplete(() {
      _sending = false;
      _txSend(); // the next, if it is due (else the tick's)
    });
  }

  /// The send timer's tick, for a test that runs no timers.
  @visibleForTesting
  void txTick() => _txSend();

  /// Nothing waits and nothing is held (a test's teardown).
  @visibleForTesting
  void resetForTest() {
    _tick?.cancel();
    _txT?.cancel();
    _leaseT?.cancel();
    _silentT?.cancel();
    _tick = _txT = _leaseT = _silentT = null;
    _rx = null;
    _pb = null;
    playing = null;
    playingClip = null;
    _viewers = _fleetViewers = 0;
    _leasing = _outOn = _txOn = pressed = _sending = _onAir = false;
    _pressConv = lastConv = null;
    _txRec.clear();
    conv = '';
    convVoice = boardOpus = false;
    _txOpus?.dispose();
    _txOpus = null;
    _with = null;
    _txq.clear();
    _txAcc.clear();
    _until = 0;
    _sentAt = -1000;
    _doneKey = '';
    state = src = peer = note = '';
    keepClips = false;
    freq = 0;
    sealed = null;
    cipher = '';
    refused = silent = false;
    ch = mhz = heardCh = 0;
    bad = txSent = txDropped = 0;
    signal.value = null;
    micDb.value = -140;
    overs.clear();
  }
}
