// The Talk tab: TALK, the walkie-talkie (data/talk.dart), push to talk over the OUI-SPY Mesh with
// the board here (a Recon or an OUI SPY, on Bluetooth or USB). At the top the walkie's frequency
// as the board says it (2427 MHZ, CH 4), a strip of the 2.4 GHz band that lights at the channel
// each frame comes on, as strong as it was heard, and who has the floor (talking, BUSY, ON THE
// AIR); then the big hold-to-talk button (a press of the mouse on the Mac, or Space), which
// microphone it talks with (this phone's or this Mac's, or the board's: greyed out on an OUI SPY,
// which has none), the switches (voice played here, the board's chirp when voice comes in, the
// board's own microphone heard here) and the overs heard, kept, newest first: a tap plays one, the
// bin deletes it. While the tab is on view the app holds the lease: the board streams what it hears
// (and a Recon's C5 parks on TALK's channel); out of view, another tab or a page over it, it lets go.
// The tab runs the window's whole width, like the others; a wide window (the Mac and Linux apps, a
// tablet on its side) puts the walkie in a column on the left and the rest beside it.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/scheduler.dart' show Ticker;
import 'package:flutter/services.dart';
import 'package:intl/intl.dart' show DateFormat;

import '../data/blue_modes.dart' show Board;
import '../data/car_screen.dart' show CarScreen;
import '../data/desk.dart' show deskModifierHeld, machineCap, thisMachine;
import '../data/steady.dart';
import '../data/talk.dart';
import '../data/talk_chat.dart' show TalkChat;
import '../data/talk_codec.dart' show talkMhz;
import '../data/usb_link.dart' show boardLinks;
import '../main.dart';
import '../theme.dart';
import 'chat_style.dart' show chatName;
import 'feed_view.dart' show linkEmpty;
import 'shown.dart' show SelectBuilder, pageShown;
import 'talk_chat_view.dart' show TalkChatView, chatTwoPaneWidth;
import 'talk_press.dart';

/// A talker's name: the fleet's name for the node, else its id.
String talkerName(String id) {
  if (id.isEmpty) return 'Someone';
  try {
    return App.I.m.nodeName(id);
  } catch (_) {
    return id; // no app (a test that draws the page alone)
  }
}

/// The board in the app's words ("the Recon", "the OUI SPY", "the board"), and whose ("the
/// Recon's").
String get _board => Board.I.who;
String get _boards => "${Board.I.who}'s";

/// What of the board the page shows: it is built again when one of these changes, not with every
/// line the board prints.
String _boardSig() => '${Board.I.attached} ${Board.I.local} ${Board.I.family} ${Board.I.fwKind}';

/// Talk's two halves: Voice on the left, Chat on the right (the segment at the top, kept as the
/// app runs). Only the one shown is built: the voice's lease, and with it a Recon's C5 parked on
/// TALK's channel, only while Voice is on view; Chat needs neither.
final talkTab = ValueNotifier<int>(0);

class TalkView extends StatelessWidget {
  const TalkView({super.key});

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    // the chat's unread count on its tab
    listenable: Listenable.merge([talkTab, TalkChat.I]),
    builder: (context, _) {
      final v = talkTab.value, n = TalkChat.I.unread;
      final pick = Seg<int>(
        key: const ValueKey('talk-tabs'),
        items: [(0, 'Voice'), (1, n > 0 ? 'Chat  ${n > 99 ? '99+' : n}' : 'Chat')],
        value: v,
        onChanged: (t) => talkTab.value = t,
      );
      // a car's low, wide screen: it stands at the top of each one's column
      if (CarSplit.of(context)) return v == 0 ? TalkVoice(lead: [pick]) : TalkChatView(lead: [pick]);
      // the whole page, as wide as the window, like every other tab (on the Mac and Linux apps it
      // was held to a page of rows, 980 wide, centred: the user, "talk doesn't span the whole
      // viewport area like other tabs do in the mac recon app"); a wide window splits it instead
      return Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Padding(padding: const EdgeInsets.fromLTRB(16, 8, 16, 0), child: pick),
          Expanded(child: v == 0 ? const TalkVoice() : const TalkChatView()),
        ],
      );
    },
  );
}

/// From this width Voice runs in two columns, as Chat shows its list and a thread side by side:
/// the walkie on the left (the frequency, the band, who has the floor, the button and the
/// microphone it talks with), the channel, the switches and the overs heard on the right.
/// Narrower (a phone, a tablet upright), one column: the walkie at the top, the rest under it.
const talkWideFrom = chatTwoPaneWidth;

/// Talk > Voice: the walkie (the page that was all of Talk).
class TalkVoice extends StatefulWidget {
  const TalkVoice({super.key, this.lead = const []});

  /// What stands over the button on a car's low, wide screen (Voice | Chat).
  final List<Widget> lead;

  @override
  State<TalkVoice> createState() => _TalkVoiceState();
}

class _TalkVoiceState extends State<TalkVoice> {
  bool _space = false;
  bool _shown = false; // the tab on view: the tabs stay built out of sight (main.dart's IndexedStack)
  bool _leased = false; // this page's lease asked of Talk and not yet let go

  @override
  void initState() {
    super.initState();
    if (desktopApp) HardwareKeyboard.instance.addHandler(_key);
  }

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    // on view: the board streams its voice here (and a Recon's C5 parks on TALK's channel); out of
    // view, another tab or a page over it: let go. Asked after this frame, not in it.
    _shown = pageShown(context);
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (mounted) _lease(_shown);
    });
  }

  void _lease(bool on) {
    if (on == _leased) return;
    _leased = on;
    if (!on && _space) {
      _space = false;
      unawaited(Talk.I.press(false));
    }
    Talk.I.view(on);
  }

  @override
  void dispose() {
    if (desktopApp) HardwareKeyboard.instance.removeHandler(_key);
    if (_space) unawaited(Talk.I.press(false));
    if (_leased) Future.microtask(() => Talk.I.view(false));
    super.dispose();
  }

  /// A desktop: Space held is the button held, while this tab is the one on view and no text box
  /// has the cursor (a space typed is a space).
  bool _key(KeyEvent e) {
    if (!mounted || !_shown || e.logicalKey != LogicalKeyboardKey.space || !(ModalRoute.of(context)?.isCurrent ?? false)) return false;
    if (FocusManager.instance.primaryFocus?.context?.findAncestorStateOfType<EditableTextState>() != null) return false;
    if (e is KeyDownEvent && !_space && !deskModifierHeld()) {
      _space = true;
      unawaited(Talk.I.press(true));
    } else if (e is KeyUpEvent && _space) {
      _space = false;
      unawaited(Talk.I.press(false));
    }
    return true; // not a switch toggled under it
  }

  @override
  Widget build(BuildContext context) => SelectBuilder<String>(
    listenable: Board.I,
    select: _boardSig,
    builder: (context) => ListenableBuilder(
      listenable: Talk.I,
      builder: (context, _) {
        if (!Board.I.attached) {
          return carLead(
            context,
            widget.lead,
            linkEmpty(context, 'No board on $thisMachine', 'Connect a Recon or an OUI SPY over $boardLinks: TALK uses its radio.', icon: Ph.microphone),
          );
        }
        final t = Talk.I;
        const face = [TalkFreq(), Padding(padding: EdgeInsets.fromLTRB(16, 2, 16, 0), child: TalkStrip()), _Floor()];
        // a car's low, wide screen: the button large in the column, found without looking for it, and
        // the microphone it talks with; the frequency, who has the floor and the rest beside it
        if (CarSplit.of(context)) {
          return LayoutBuilder(
            builder: (context, box) => CarSplit(
              side: [
                ...widget.lead,
                Center(child: TalkButton(size: math.min(CarSplit.sideOf(box.maxWidth) - 20, box.maxHeight - 168).clamp(120.0, 220.0))),
                _MicPick(t),
              ],
              child: ListView(
                padding: const EdgeInsets.only(bottom: 16),
                children: [
                  ...face,
                  _Channel(t),
                  _Switches(t),
                  _Overs(t),
                ],
              ),
            ),
          );
        }
        // a short screen (a small phone): a smaller button, so the list under it has room
        final button = Center(child: TalkButton(size: MediaQuery.sizeOf(context).height < 720 ? 120 : 148, hint: desktopApp ? 'or hold Space' : null));
        return LayoutBuilder(
          builder: (context, box) {
            if (box.maxWidth < talkWideFrom) {
              return Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  ...face,
                  const SizedBox(height: 6),
                  button,
                  const SizedBox(height: 6),
                  Expanded(
                    child: ListView(
                      padding: const EdgeInsets.only(bottom: 20),
                      children: [
                        _Channel(t),
                        _MicPick(t),
                        _Switches(t),
                        _Overs(t),
                      ],
                    ),
                  ),
                ],
              );
            }
            // a wide window: the walkie down the left, its button in the middle of the room under
            // the band and the microphone it talks with under the button (the column scrolls only
            // on a window too short for it); the rest on the right, scrolling on its own
            return Row(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                Expanded(
                  flex: 9,
                  child: CustomScrollView(
                    key: const ValueKey('talk-walkie'),
                    primary: false,
                    slivers: [
                      SliverFillRemaining(
                        hasScrollBody: false,
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.stretch,
                          children: [
                            ...face,
                            Expanded(
                              child: Column(
                                mainAxisAlignment: MainAxisAlignment.center,
                                crossAxisAlignment: CrossAxisAlignment.stretch,
                                children: [const SizedBox(height: 12), button, const SizedBox(height: 6), _MicPick(t), const SizedBox(height: 20)],
                              ),
                            ),
                          ],
                        ),
                      ),
                    ],
                  ),
                ),
                Expanded(
                  flex: 11,
                  child: ListView(
                    key: const ValueKey('talk-side'),
                    primary: false,
                    padding: const EdgeInsets.only(bottom: 20),
                    children: [
                      _Channel(t),
                      _Switches(t),
                      _Overs(t),
                    ],
                  ),
                ),
              ],
            );
          },
        );
      },
    ),
  );
}

// ------------------------------------------------------------ the frequency

/// The voice's seal: a closed lock and the cipher in green, or an open lock and NOT ENCRYPTED in
/// red (a board with no fleet key sends its voice in the clear).
class TalkSeal extends StatelessWidget {
  const TalkSeal(this.cipher, {super.key});
  final String cipher;

  @override
  Widget build(BuildContext context) {
    final on = cipher != 'none';
    final c = on ? C.green : C.red;
    return Row(
      key: const ValueKey('talk-seal'),
      mainAxisSize: MainAxisSize.min,
      children: [
        Icon(on ? PhF.lockSimple : Ph.lockSimpleOpen, size: 14, color: c),
        const SizedBox(width: 4),
        Text(
          on ? cipher.toUpperCase() : 'NOT ENCRYPTED',
          maxLines: 1,
          softWrap: false,
          style: TextStyle(fontFamily: mono, fontSize: 12, fontWeight: FontWeight.w700, letterSpacing: 0.6, color: c),
        ),
      ],
    );
  }
}

/// The walkie's frequency, large, as the board says it (TALKST's mhz and ch; the channel its
/// frames came on until it has said), and the floor's state beside it.
class TalkFreq extends StatelessWidget {
  const TalkFreq({super.key});

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Talk.I,
    builder: (context, _) => GestureDetector(
      behavior: HitTestBehavior.opaque,
      onTap: Talk.I.freqSettable ? () => unawaited(pickTalkChannel(context)) : null,
      child: _freq(),
    ),
  );

  Widget _freq() {
    final t = Talk.I;
    final ch = t.ch > 0 ? t.ch : t.heardCh;
    final mhz = t.mhz > 0 ? t.mhz : (ch > 0 ? talkMhz(ch) : 0);
    final (word, c) = talkStateWord(t);
    // the frequency, its channel and the seal as one group, scaled down together on a narrow phone
    // (BUSY and channel 11 already overflowed a 360-wide one), the state word whole at the right
    return Padding(
      padding: const EdgeInsets.fromLTRB(18, 8, 16, 4),
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.end,
        children: [
          Expanded(
            child: FittedBox(
              fit: BoxFit.scaleDown,
              alignment: Alignment.bottomLeft,
              child: Row(
                mainAxisSize: MainAxisSize.min,
                crossAxisAlignment: CrossAxisAlignment.end,
                children: [
                  Text(
                    mhz > 0 ? '$mhz' : '----',
                    key: const ValueKey('talk-mhz'),
                    style: TextStyle(
                      fontFamily: mono,
                      fontSize: 34,
                      fontWeight: FontWeight.w700,
                      letterSpacing: -0.5,
                      height: 1.0,
                      color: mhz > 0 ? C.text : C.faint,
                      fontFeatures: const [FontFeature.tabularFigures()],
                    ),
                  ),
                  const SizedBox(width: 6),
                  Padding(padding: const EdgeInsets.only(bottom: 3), child: Text('MHZ', style: T.label.copyWith(color: mhz > 0 ? C.silk : C.faint))),
                  const SizedBox(width: 14),
                  Padding(
                    padding: const EdgeInsets.only(bottom: 1),
                    child: Text(
                      ch > 0 ? 'CH $ch' : 'CH -',
                      key: const ValueKey('talk-ch'),
                      style: TextStyle(fontFamily: mono, fontSize: 18, fontWeight: FontWeight.w700, letterSpacing: 0.6, color: ch > 0 ? C.accent : C.faint),
                    ),
                  ),
                  // the seal, as the board says it: AES-256-GCM under the fleet key, or NOT ENCRYPTED
                  if (t.cipherShown.isNotEmpty) ...[
                    const SizedBox(width: 12),
                    Padding(padding: const EdgeInsets.only(bottom: 3), child: TalkSeal(t.cipherShown)),
                  ],
                ],
              ),
            ),
          ),
          const SizedBox(width: 10),
          Padding(padding: const EdgeInsets.only(bottom: 4), child: Tag(word, color: c)),
        ],
      ),
    );
  }
}

/// The floor's state in one word, and its colour: ON AIR (red), RX (green), BUSY (amber), IDLE.
(String, Color) talkStateWord(Talk t) {
  if (!t.supported) return ('OFF', C.faint);
  if (t.silent) return ('NO TALK', C.amber);
  return switch (t.state) {
    'tx' => ('ON AIR', C.red),
    'rx' => ('RX', C.green),
    'busy' => ('BUSY', C.amber),
    'idle' => (t.rxKind == 2 ? 'MIC' : 'IDLE', t.rxKind == 2 ? C.cyan : C.silk),
    _ => ('WAIT', C.muted),
  };
}

// ------------------------------------------------------------ the signal strip

/// The 2.4 GHz band, channels 1 to 11, lit like an SDR's trace at the channel each frame comes
/// on, as high as it was heard (-100 to -30 dBm) and fading once frames stop; the talk channel
/// marked, the newest rssi beside it.
class TalkStrip extends StatefulWidget {
  const TalkStrip({super.key, this.height = 50});
  final double height;

  @override
  State<TalkStrip> createState() => _TalkStripState();
}

class _TalkStripState extends State<TalkStrip> with SingleTickerProviderStateMixin {
  late final Ticker _ticker;
  final _frame = ValueNotifier<int>(0);
  double _peak = 0; // the held peak, 0..1
  int _peakAt = 0;

  @override
  void initState() {
    super.initState();
    _ticker = createTicker((_) {
      _frame.value++;
      final s = Talk.I.signal.value;
      if (s == null || Talk.I.ms() - s.at > 1500) _ticker.stop(); // faded out: nothing to draw again
    });
    Talk.I.signal.addListener(_sig);
  }

  @override
  void dispose() {
    Talk.I.signal.removeListener(_sig);
    _ticker.dispose();
    _frame.dispose();
    super.dispose();
  }

  void _sig() {
    final s = Talk.I.signal.value;
    if (s != null) {
      final h = _height(s.rssi);
      if (h >= _peak || Talk.I.ms() - _peakAt > 2000) {
        _peak = h;
        _peakAt = s.at;
      }
    }
    if (!_ticker.isActive) _ticker.start();
  }

  static double _height(int rssi) => rssi == 0 ? 0.5 : ((rssi + 100) / 70).clamp(0.05, 1.0);

  @override
  Widget build(BuildContext context) => Container(
    height: widget.height,
    decoration: BoxDecoration(
      color: C.bg.withValues(alpha: 0.72),
      borderRadius: BorderRadius.circular(3),
      border: Border.all(color: C.silkLine),
    ),
    child: CustomPaint(
      painter: _StripPainter(this, repaint: Listenable.merge([_frame, Talk.I.signal, Talk.I])), // Talk: the talk channel's mark
      size: Size.infinite,
    ),
  );
}

class _StripPainter extends CustomPainter {
  _StripPainter(this.s, {required Listenable repaint}) : super(repaint: repaint);
  final _TalkStripState s;

  static const lo = 2401.0, hi = 2473.0; // channels 1 to 11, 22 MHz wide each

  @override
  void paint(Canvas canvas, Size size) {
    final t = Talk.I;
    final w = size.width, h = size.height;
    const pad = 6.0, foot = 13.0; // the channel numbers along the foot
    final plotH = h - foot - pad;
    double x(double mhz) => pad + (mhz - lo) / (hi - lo) * (w - 2 * pad);
    final rule = Paint()
      ..color = C.silkLine
      ..strokeWidth = 1;
    canvas.drawLine(Offset(pad, pad + plotH), Offset(w - pad, pad + plotH), rule);
    final talkCh = t.ch > 0 ? t.ch : t.heardCh;
    for (var c = 1; c <= 11; c++) {
      final cx = x(talkMhz(c).toDouble());
      final on = c == talkCh;
      canvas.drawLine(Offset(cx, pad + plotH), Offset(cx, pad + plotH + 3), rule);
      if (on || c == 1 || c == 6 || c == 11) {
        final tp = TextPainter(
          text: TextSpan(
            text: '$c',
            style: TextStyle(fontFamily: mono, fontSize: 9, fontWeight: on ? FontWeight.w800 : FontWeight.w500, color: on ? C.accent : C.silk),
          ),
          textDirection: TextDirection.ltr,
        )..layout();
        tp.paint(canvas, Offset(cx - tp.width / 2, pad + plotH + 3));
      }
      if (on) {
        // the talk channel: a dashed mark up the plot
        final m = Paint()
          ..color = C.accent.withValues(alpha: 0.5)
          ..strokeWidth = 1;
        for (var y = pad; y < pad + plotH; y += 6) {
          canvas.drawLine(Offset(cx, y), Offset(cx, math.min(y + 3, pad + plotH)), m);
        }
      }
    }
    final sig = t.signal.value;
    if (sig == null) return;
    final age = t.ms() - sig.at;
    if (age > 1500) return;
    final fade = (1 - math.max(0, age - 200) / 1300).clamp(0.0, 1.0);
    final ch = sig.ch > 0 ? sig.ch : talkCh;
    if (ch <= 0) return;
    final level = _TalkStripState._height(sig.rssi);
    final c = sig.rssi == 0 ? C.muted : C.rssi(sig.rssi);
    // the channel's shape: flat across its middle 16 MHz, falling off to its 22 MHz edges
    final f0 = talkMhz(ch).toDouble();
    final base = pad + plotH, top = pad + plotH * (1 - level);
    final path = Path()
      ..moveTo(x(f0 - 11), base)
      ..cubicTo(x(f0 - 9), base, x(f0 - 9), top, x(f0 - 7), top)
      ..lineTo(x(f0 + 7), top)
      ..cubicTo(x(f0 + 9), top, x(f0 + 9), base, x(f0 + 11), base)
      ..close();
    canvas.drawPath(path, Paint()..color = c.withValues(alpha: 0.28 * fade));
    canvas.drawPath(
      path,
      Paint()
        ..color = c.withValues(alpha: fade)
        ..style = PaintingStyle.stroke
        ..strokeWidth = 1.4,
    );
    // the held peak: a short rule over the channel
    if (t.ms() - s._peakAt < 2000 && s._peak > 0) {
      final py = pad + plotH * (1 - s._peak);
      canvas.drawLine(Offset(x(f0 - 7), py), Offset(x(f0 + 7), py), Paint()
        ..color = c.withValues(alpha: 0.7)
        ..strokeWidth = 1);
    }
    final tp = TextPainter(
      text: TextSpan(
        text: sig.rssi == 0 ? '-- dBm' : '${sig.rssi} dBm',
        style: TextStyle(fontFamily: mono, fontSize: 11, fontWeight: FontWeight.w700, color: c.withValues(alpha: fade)),
      ),
      textDirection: TextDirection.ltr,
    )..layout();
    final tx = x(f0) + 16 + tp.width < w - pad ? x(f0) + 16 : x(f0) - 16 - tp.width;
    tp.paint(canvas, Offset(tx, pad));
  }

  @override
  bool shouldRepaint(_StripPainter o) => false; // it repaints on its listenables
}

// ------------------------------------------------------------ who has the floor

class _Floor extends StatelessWidget {
  const _Floor();

  @override
  Widget build(BuildContext context) => ListenableBuilder(listenable: Talk.I, builder: (context, _) => _floor());

  Widget _floor() {
    final t = Talk.I;
    final (text, c) = talkFloorText(t);
    return Padding(
      padding: const EdgeInsets.fromLTRB(18, 8, 18, 0),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text(text, key: const ValueKey('talk-floor'), style: T.row.copyWith(color: c, fontWeight: FontWeight.w700)),
          if (t.note.isNotEmpty) ...[
            const SizedBox(height: 3),
            Text(t.note, key: const ValueKey('talk-note'), style: T.meta.copyWith(color: C.amber, height: 1.35)),
          ],
        ],
      ),
    );
  }
}

/// Who has the floor, in words, and its colour.
(String, Color) talkFloorText(Talk t) {
  if (!Board.I.local) return ('TALK needs the board on $thisMachine: $boardLinks', C.muted);
  if (!t.supported) return ("${Board.I.whoCap}'s firmware has no TALK", C.muted);
  if (t.silent) return ('No answer from $_board: its firmware has no TALK yet', C.amber);
  final who = talkerName(t.peer.isNotEmpty ? t.peer : t.rxId);
  // an over in a direct message or a group: which (the board's word, else the over heard here)
  final cv = t.conv.isNotEmpty ? t.conv : (t.rxConv ?? '');
  final inConv = cv.isEmpty ? '' : (cv.startsWith('g') ? ' in ${chatName(TalkChat.I.peek(cv))}' : (t.state == 'tx' ? ' to ${talkerName(cv)}' : ' to you'));
  return switch (t.state) {
    'tx' => ((t.src == 'app' ? 'ON THE AIR: your voice from $thisMachine' : 'ON THE AIR: $_boards microphone') + inConv, C.red),
    'rx' => ('$who is talking$inConv', C.green),
    'busy' => (t.refused && !CarScreen.I.cast ? 'BUSY: $who has the floor. Let go and press again' : 'BUSY: $who has the floor', C.amber),
    'idle' when t.rxKind == 2 => ('Hearing $_boards microphone', C.cyan),
    'idle' when CarScreen.I.cast && t.pressed => ('Waiting for the board. Tap to stop.', C.amber),
    'idle' when CarScreen.I.cast => ('Tap to talk. Tap again to stop. ${TalkPress.limit.inSeconds} s max.', C.silk),
    'idle' => ('Quiet: hold the button to talk', C.silk),
    _ => ('Waiting for $_board', C.muted),
  };
}

// ------------------------------------------------------------ the button

/// The big hold-to-talk button: held (a finger, the mouse, Space on the Mac), the microphone the
/// page picks goes on the air; red while it does, amber while BUSY. The level of this microphone
/// rings it while it talks.
class TalkButton extends StatelessWidget {
  const TalkButton({super.key, this.size = 148, this.hint});
  final double size;
  final String? hint;

  @override
  Widget build(BuildContext context) {
    final t = Talk.I;
    final can = t.canPress;
    final busy = t.pressed && (t.state == 'busy' || t.refused);
    final air = t.pressed && !busy;
    final c = !can && !t.pressed ? C.off : (busy ? C.amber : (air ? C.red : C.accent));
    final label = CarScreen.I.cast
        ? (air ? 'TAP TO STOP' : (t.state == 'busy' ? 'BUSY' : 'TAP TO TALK'))
        : (busy ? 'BUSY' : (air ? 'ON THE AIR' : 'HOLD TO TALK'));
    return Column(
      mainAxisSize: MainAxisSize.min,
      children: [
        TalkPress(
          key: const ValueKey('talk-button'),
          child: SizedBox(
            width: size,
            height: size,
            child: ValueListenableBuilder<double>(
              valueListenable: t.micDb,
              builder: (context, db, _) => CustomPaint(
                painter: _Ring(c, t.pressed && t.micNow == TalkMic.app ? ((db + 60) / 60).clamp(0.0, 1.0) : 0),
                child: Center(
                  child: Container(
                    width: size - 18,
                    height: size - 18,
                    decoration: BoxDecoration(
                      shape: BoxShape.circle,
                      color: air || busy ? c : c.withValues(alpha: 0.08),
                      border: Border.all(color: c, width: 2),
                    ),
                    child: Column(
                      mainAxisAlignment: MainAxisAlignment.center,
                      children: [
                        Icon(air ? (CarScreen.I.cast ? PhF.stop : PhF.microphone) : Ph.microphone, size: size * 0.23, color: air || busy ? C.bg : c),
                        const SizedBox(height: 6),
                        // (as wide as the ring is there at most: larger type never runs over it)
                        SizedBox(
                          width: (size - 18) * 0.86,
                          child: FittedBox(
                            fit: BoxFit.scaleDown,
                            child: Text(
                              label,
                              style: TextStyle(fontFamily: mono, fontSize: size * 0.078, fontWeight: FontWeight.w800, letterSpacing: 1.2, color: air || busy ? C.bg : c),
                            ),
                          ),
                        ),
                      ],
                    ),
                  ),
                ),
              ),
            ),
          ),
        ),
        if (hint != null) Padding(padding: const EdgeInsets.only(top: 2), child: Text(hint!.toUpperCase(), style: T.silk.copyWith(fontSize: 9))),
      ],
    );
  }
}

/// The ring round the button: this microphone's level, as an arc from the top.
class _Ring extends CustomPainter {
  _Ring(this.c, this.level);
  final Color c;
  final double level;

  @override
  void paint(Canvas canvas, Size size) {
    final r = Rect.fromCircle(center: size.center(Offset.zero), radius: size.width / 2 - 3);
    canvas.drawCircle(r.center, r.width / 2, Paint()
      ..color = C.silkLine
      ..style = PaintingStyle.stroke
      ..strokeWidth = 2);
    if (level <= 0) return;
    canvas.drawArc(r, -math.pi / 2, 2 * math.pi * level, false, Paint()
      ..color = c
      ..style = PaintingStyle.stroke
      ..strokeWidth = 4
      ..strokeCap = StrokeCap.round);
  }

  @override
  bool shouldRepaint(_Ring o) => o.c != c || o.level != level;
}

// ------------------------------------------------------------ the microphone and the switches

class _MicPick extends StatelessWidget {
  const _MicPick(this.t);
  final Talk t;

  @override
  Widget build(BuildContext context) {
    final mine = machineCap;
    return Padding(
      padding: carMargin(context, const EdgeInsets.fromLTRB(16, 8, 16, 0)),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Text('TALK WITH', style: T.silk.copyWith(fontSize: 9.5, letterSpacing: 1.4)),
          const SizedBox(height: 5),
          Seg<TalkMic>(
            key: const ValueKey('talk-mic'),
            items: [(TalkMic.app, '$mine mic'), (TalkMic.board, "${Board.I.ouiSpy ? 'OUI SPY' : (Board.I.named == 'board' ? 'Board' : 'Recon')} mic")],
            value: t.micNow,
            // grey out, never hide: an OUI SPY has no microphone, and a phone or computer without
            // TALK's audio has none here
            off: {if (!t.boardMic) TalkMic.board, if (!t.here) TalkMic.app},
            onChanged: (m) => unawaited(t.setMic(m)),
          ),
        ],
      ),
    );
  }
}

/// TALK's channel picked: the mesh's own, or 1 to 11 (a Recon's C5 parks there and the mesh stays
/// where it is). Greyed on an OUI SPY, which has the one radio: the mesh's channel.
Future<void> pickTalkChannel(BuildContext context) async {
  final t = Talk.I;
  if (!t.freqSettable) return;
  final f = await askOne<int>(context, 'Talk channel', [
    (0, "The mesh's own", null),
    for (var i = 1; i <= 11; i++) (i, 'Channel $i', '${talkMhz(i)} MHz'),
  ], now: t.freq, beside: true);
  if (f != null && f != t.freq) await t.setFreq(f);
}

class _Channel extends StatelessWidget {
  const _Channel(this.t);
  final Talk t;

  @override
  Widget build(BuildContext context) {
    final ch = t.ch > 0 ? t.ch : t.heardCh;
    final mhz = t.mhz > 0 ? t.mhz : (ch > 0 ? talkMhz(ch) : 0);
    final what = t.freq == 0
        ? "The mesh's own${ch > 0 ? ': channel $ch, $mhz MHz' : ''}"
        : "Channel ${t.freq}, ${talkMhz(t.freq)} MHz: the C5 talks there, the mesh stays on its own. An OUI SPY talks only on the mesh's channel: to talk with one, pick Mesh channel";
    return Group(
      title: 'Channel',
      children: [
        Tile(
          icon: Ph.broadcast,
          color: t.freqSettable ? C.accent : C.muted,
          title: t.freq == 0 ? 'Mesh channel' : 'Channel ${t.freq}',
          subtitle: Text(t.freqSettable ? what : "An OUI SPY talks on the mesh's channel: it has one radio", style: T.meta),
          off: !t.freqSettable,
          onTap: t.freqSettable ? () => unawaited(pickTalkChannel(context)) : null,
          trailing: t.freqSettable ? const Icon(Ph.caretRight, size: 15, color: C.silkMark) : null,
        ),
      ],
    );
  }
}

class _Switches extends StatelessWidget {
  const _Switches(this.t);
  final Talk t;

  @override
  Widget build(BuildContext context) {
    final mine = thisMachine;
    return Group(
      title: 'Listen',
      children: [
        Tile(
          icon: Ph.speakerHigh,
          color: t.playHere ? C.accent : C.muted,
          title: 'Play voice here',
          subtitle: Text(t.here ? 'What $_board hears plays on $mine, live' : 'Voice plays on the phone app and the Mac and Linux apps', style: T.meta),
          off: !t.here,
          trailing: Switch(key: const ValueKey('talk-play'), value: t.playHere && t.here, onChanged: t.here ? (v) => unawaited(t.setPlayHere(v)) : null),
        ),
        Tile(
          icon: Ph.bellRinging,
          color: t.chirp ? C.accent : C.muted,
          title: 'Chirp on the board',
          subtitle: Text('${Board.I.whoCap} chirps when voice comes in', style: T.meta),
          off: !t.supported,
          trailing: Switch(key: const ValueKey('talk-chirp'), value: t.chirp, onChanged: t.supported ? (v) => unawaited(t.setChirp(v)) : null),
        ),
        Tile(
          icon: Ph.floppyDisk,
          color: t.keepClips ? C.accent : C.muted,
          title: "Keep what's heard",
          subtitle: Text(t.keepClips ? 'Each over saved on $mine as a WAV clip, to play again' : 'Off: overs play live, nothing is saved', style: T.meta),
          trailing: Switch(key: const ValueKey('talk-keep'), value: t.keepClips, onChanged: (v) => unawaited(t.setKeepClips(v))),
        ),
        Tile(
          icon: Ph.ear,
          color: t.hearBoard && t.boardMic ? C.accent : C.muted,
          title: "Hear the board's mic",
          subtitle: Text(t.boardMic ? 'What its microphone hears plays here: $_board as a microphone' : 'An OUI SPY has no microphone', style: T.meta),
          off: !t.boardMic,
          trailing: Switch(key: const ValueKey('talk-hear-board'), value: t.hearBoard && t.boardMic, onChanged: t.boardMic ? (v) => unawaited(t.setHearBoard(v)) : null),
        ),
      ],
    );
  }
}

// ------------------------------------------------------------ the overs kept

class _Overs extends StatelessWidget {
  const _Overs(this.t);
  final Talk t;

  @override
  Widget build(BuildContext context) {
    final head = SectionHead('Heard', icon: Ph.waveform, trailing: Text('${t.overs.length} of ${Talk.keep} kept', style: T.meta));
    if (t.overs.isEmpty) {
      return Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          head,
          Padding(
            padding: const EdgeInsets.fromLTRB(18, 0, 18, 0),
            child: Text(
              t.keepClips ? 'Each over heard is kept here to play again, the newest first.' : "Keep what's heard is off: overs play live and nothing is saved.",
              style: T.meta.copyWith(height: 1.4),
            ),
          ),
        ],
      );
    }
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        head,
        Panel(
          padding: EdgeInsets.zero,
          margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
          child: Column(
            children: [
              for (final (i, o) in t.overs.indexed) ...[if (i > 0) const Divider(indent: 16, endIndent: 16, color: C.silkLine), TalkOverRow(o)],
            ],
          ),
        ),
      ],
    );
  }
}

/// One over kept: who, when, how long and how strong; a tap plays it (or stops it), the bin
/// deletes it.
class TalkOverRow extends StatelessWidget {
  const TalkOverRow(this.o, {super.key});
  final TalkOver o;

  static String when(double t) {
    final d = DateTime.fromMillisecondsSinceEpoch((t * 1000).round()), now = timeNow();
    final today = d.year == now.year && d.month == now.month && d.day == now.day;
    return DateFormat(today ? 'HH:mm:ss' : 'MMM d HH:mm').format(d);
  }

  @override
  Widget build(BuildContext context) {
    final t = Talk.I;
    final on = identical(t.playing, o);
    // an over on the air: none plays till it is done; and none where there is no speaker for it
    final live = t.rxKind == 1 || !t.here;
    final secs = o.secs < 10 ? o.secs.toStringAsFixed(1) : o.secs.round().toString();
    return Tile(
      key: ValueKey('talk-over-${o.file}'),
      icon: on ? PhF.stop : PhF.play,
      color: on ? C.green : (live ? C.faint : C.accent),
      title: talkerName(o.id),
      titleColor: on ? C.green : null,
      subtitle: Text(
        [when(o.t), '$secs s', if (o.rssi != 0) '${o.rssi} dBm', if (o.ch > 0) 'CH ${o.ch}'].join('  ·  '),
        style: T.code.copyWith(fontSize: 11.5, color: o.rssi != 0 ? C.soft : C.muted),
      ),
      onTap: on ? t.stopPlaying : (live ? null : () => unawaited(t.play(o))),
      trailing: IconButton(
        key: ValueKey('talk-del-${o.file}'),
        tooltip: 'Delete',
        icon: const Icon(Ph.trash, size: 18, color: C.silk),
        onPressed: () => unawaited(t.forget(o)),
      ),
    );
  }
}
