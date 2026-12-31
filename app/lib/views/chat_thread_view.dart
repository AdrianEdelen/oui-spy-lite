// Talk > Chat, a conversation's thread: its header (its picture, name, what it is, the key it is
// sealed with, its disappearing timer; a tap opens its info), the messages, newest at the bottom
// (a day's line where the day changes; a sender's run of messages under one name; the
// conversation's own lines, a group named or a timer set, in the middle), then the line to write
// in: emoji, a picture, the text (its bytes counted, 180 at most) and send. A message of yours
// shows a tick once it went out and two once a board has it, a clock while it waits for its
// conversation's key; a long press says who has it and what it was sealed with. In a direct
// message or a group, with the field empty, send is a microphone: held, the over talks in the
// conversation (TALK, sealed under its own key), kept in the thread as a voice message, as one
// heard in it is; a strip over the line says who talks in it now.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:emoji_picker_flutter/emoji_picker_flutter.dart';
import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart' show Clipboard, ClipboardData;
import 'package:image_picker/image_picker.dart';
import 'package:intl/intl.dart' show DateFormat;

import '../data/blue_modes.dart' show Board;
import '../data/car_screen.dart' show CarScreen;
import '../data/share_out.dart' show shareFile;
import '../data/steady.dart';
import '../data/talk.dart';
import '../data/talk_chat.dart';
import '../data/talk_pic.dart' show chatPicture;
import '../data/usb_link.dart' show boardLinks;
import '../main.dart' show desktopApp;
import '../theme.dart';
import 'chat_info_view.dart';
import 'chat_style.dart';
import 'shown.dart' show pageShown;
import 'talk_press.dart';
import 'talk_view.dart' show talkerName;

/// Picks a picture ([camera]: takes one), for tests a stand-in.
typedef ChatPicker = Future<List<int>?> Function({required bool camera});

/// The picture picker: the phone's photos or its camera, a file on a desktop.
ChatPicker chatPicker = ({required bool camera}) async {
  // a phone shrinks it as it reads it (and turns it upright); chatPicture makes it mesh-sized
  final x = await ImagePicker().pickImage(source: camera ? ImageSource.camera : ImageSource.gallery, maxWidth: 1600, maxHeight: 1600);
  return x == null ? null : await x.readAsBytes();
};

class ChatThreadView extends StatefulWidget {
  const ChatThreadView(this.id, {super.key, this.onBack});

  /// The conversation's id ([ChatConv.id]).
  final String id;

  /// Back to the list (a phone's page; none beside the list on a wide window).
  final VoidCallback? onBack;

  @override
  State<ChatThreadView> createState() => _ChatThreadViewState();
}

class _ChatThreadViewState extends State<ChatThreadView> {
  final _text = TextEditingController();
  final _focus = FocusNode();
  bool _emoji = false;
  var _emojiKey = GlobalKey(); // (one picker while it is up, wherever the page has it: its search stays open)
  bool _making = false; // a picture being made small
  bool _leased = false; // TALK's lease, for its hold-to-talk (the board says who has the floor)

  @override
  void initState() {
    super.initState();
    _text.addListener(() => setState(() {}));
  }

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    // on view (this thread, and Talk the app's tab): what came in is read (after the frame: the
    // badges' builders listen)
    final shown = pageShown(context);
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (!mounted) return;
      TalkChat.I.viewing(shown ? widget.id : null);
      _askKey();
      _lease(shown && widget.id != chatFleet);
    });
  }

  /// TALK's lease while a direct message's or a group's thread shows (its hold-to-talk); a press
  /// held lets go with it.
  void _lease(bool on) {
    if (on == _leased) return;
    _leased = on;
    if (!on && Talk.I.pressConv == widget.id) unawaited(Talk.I.press(false));
    Talk.I.view(on, fleet: false);
  }

  /// A direct message with no key yet: the node's asked for (the badge changes once it comes).
  void _askKey() {
    final ch = TalkChat.I, c = ch.peek(widget.id);
    if (c.dm && ch.sealOf(c) == ChatSeal.waiting) unawaited(ch.askKey(c.id));
  }

  @override
  void didUpdateWidget(ChatThreadView old) {
    super.didUpdateWidget(old);
    if (old.id != widget.id) {
      _text.clear();
      if (Talk.I.pressConv == old.id) unawaited(Talk.I.press(false)); // (a press in the one before ends)
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (!mounted) return;
        TalkChat.I.viewing(widget.id);
        _askKey();
        _lease(widget.id != chatFleet);
      });
    }
  }

  @override
  void dispose() {
    if (TalkChat.I.onView == widget.id) TalkChat.I.onView = null;
    if (Talk.I.pressConv == widget.id) unawaited(Talk.I.press(false));
    if (_leased) Future.microtask(() => Talk.I.view(false, fleet: false));
    _text.dispose();
    _focus.dispose();
    super.dispose();
  }

  Future<void> _send() async {
    if (await TalkChat.I.send(widget.id, _text.text)) _text.clear();
    _focus.requestFocus();
  }

  /// A picture: picked (or taken), made small, sent.
  Future<void> _picture() async {
    bool? camera = false;
    if (!desktopApp) {
      camera = await showSheet<bool>(
        context: context,
        backgroundColor: C.panel,
        builder: (d) => SafeArea(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              ListTile(
                key: const ValueKey('chat-pic-photos'),
                leading: Icon(Ph.images, color: C.accent),
                title: Text('A picture from your photos', style: T.row),
                onTap: () => Navigator.pop(d, false),
              ),
              ListTile(
                key: const ValueKey('chat-pic-camera'),
                leading: Icon(Ph.camera, color: C.accent),
                title: Text('Take a picture', style: T.row),
                onTap: () => Navigator.pop(d, true),
              ),
            ],
          ),
        ),
      );
      if (camera == null) return;
    }
    List<int>? raw;
    try {
      raw = await chatPicker(camera: camera);
    } catch (_) {
      raw = null;
    }
    if (raw == null || !mounted) return;
    setState(() => _making = true);
    final jpg = await chatPicture(raw is Uint8List ? raw : Uint8List.fromList(raw));
    if (!mounted) return;
    setState(() => _making = false);
    if (jpg == null) {
      TalkChat.I.say('That picture could not be read');
      return;
    }
    await TalkChat.I.sendPic(widget.id, jpg);
  }

  void _openInfo() => unawaited(
    Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => ChatInfoView(widget.id))),
  );

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([TalkChat.I, Talk.I, Board.I]),
    builder: (context, _) {
      final ch = TalkChat.I;
      final c = ch.peek(widget.id);
      final off = ch.supported == false || !Board.I.attached || c.left;
      final seal = ch.sealOf(c);
      final bytes = utf8.encode(_text.text.trim()).length;
      final over = bytes > TalkChat.textMax;
      final busy = _making || ch.picUp != null;
      // its voice: a direct message's or a group's, under its own key, on a board that can
      final t = Talk.I;
      final talkable = !c.fleet;
      final why = !t.supported
          ? 'Talking needs a Recon or an OUI SPY on this device\'s $boardLinks'
          : !t.convVoice
          ? "${Board.I.whoCap}'s firmware cannot talk in conversations yet: update it under Fleet > Firmware"
          : seal != ChatSeal.own
          ? 'Talking here needs this conversation\'s own key'
          : !t.canPress
          ? 'No microphone to talk with here'
          : '';
      final canTalk = talkable && !off && why.isEmpty;
      final strip = talkable ? _voiceStrip(c) : null;
      final car = CarScreen.I.on;
      return LayoutBuilder(
        builder: (context, box) {
          // a car's low screen with the keyboard or the emoji up: what was said and the box, what there is to
          // know of the conversation once they are down again
          final low = car && (box.maxHeight < 260 || _emoji);
          final emojiH = car ? (box.maxHeight - 206).clamp(120.0, 290.0) : 290.0;
          final emoji = EmojiPicker(
            key: _emojiKey,
            textEditingController: _text,
            config: Config(
              height: car ? null : emojiH,
              checkPlatformCompatibility: true,
              emojiViewConfig: EmojiViewConfig(
                backgroundColor: C.bg,
                columns: car ? (box.maxWidth / 46).floor() : (desktopApp ? 12 : 8),
                emojiSizeMax: desktopApp ? 24 : 28,
                noRecents: Text('Your recent ones show here', style: T.meta),
              ),
              categoryViewConfig: CategoryViewConfig(
                backgroundColor: C.panel,
                indicatorColor: C.accent,
                iconColor: C.faint,
                iconColorSelected: C.accent,
                backspaceColor: C.accent,
                dividerColor: C.silkLine,
              ),
              bottomActionBarConfig: const BottomActionBarConfig(backgroundColor: C.panel, buttonColor: C.panel, buttonIconColor: C.silk),
              searchViewConfig: SearchViewConfig(backgroundColor: C.panel, buttonIconColor: C.accent, hintTextStyle: T.meta, inputTextStyle: T.row),
              skinToneConfig: SkinToneConfig(dialogBackgroundColor: C.panel2, indicatorColor: C.accent),
            ),
          );
          // the emoji's own search typed into there: it alone over the keyboard, with the message so far
          if (car && _emoji && !off && CarTyping.of(context)) {
            return Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                Expanded(
                  child: SingleChildScrollView(
                    reverse: true,
                    padding: const EdgeInsets.fromLTRB(16, 8, 16, 8),
                    child: Text(_text.text, style: T.row.copyWith(fontWeight: FontWeight.w400)),
                  ),
                ),
                SizedBox(key: const ValueKey('chat-emoji-panel'), height: 112, child: emoji),
              ],
            );
          }
          return Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              _Head(c, onBack: widget.onBack, onInfo: _openInfo),
              const Divider(color: C.silkLine),
              Expanded(child: _Messages(ch, c)),
              if (low)
                const SizedBox.shrink()
              else if (ch.supported == false)
                _Note("${Board.I.whoCap}'s firmware has no CHAT yet: update it under Fleet > Firmware.", C.amber)
              else if (!Board.I.attached)
                _Note('No board: messages go out over its radio. Connect one over $boardLinks.', C.amber)
              else if (c.left)
                const _Note('You are no longer in this group: its messages do not come here.', C.amber)
              else if (seal == ChatSeal.changed)
                _Note(
                  "${chatName(c)}'s board says it has a new key. Messages still go under the one you had: if ${chatName(c)} reset their board, they cannot read them until you trust the new key. Compare the safety code in the conversation's info first.",
                  C.red,
                  key: const ValueKey('chat-key-changed'),
                  onTap: _openInfo,
                )
              else if (seal == ChatSeal.waiting && c.dm)
                _Note("No key from ${chatName(c)}'s board yet: it was asked for. What you send waits here and goes once it comes.", C.amber, key: const ValueKey('chat-key-waiting'))
              else if (seal == ChatSeal.waiting && c.group && ch.thread(c.id).any((m) => m.waiting))
                const _Note("The group's key is being made and handed to its members: what you send goes once it is.", C.amber, key: ValueKey('chat-key-waiting'))
              else if (chatPqNote(c) case final say?)
                _Note(say, C.amber, key: const ValueKey('chat-pq-note'), onTap: _openInfo),
              if (ch.note.isNotEmpty) _Note(ch.note, C.red, key: const ValueKey('chat-note')),
              ?strip,
              if (busy)
                Padding(
                  key: const ValueKey('chat-pic-up'),
                  padding: const EdgeInsets.fromLTRB(16, 8, 16, 0),
                  child: Row(
                    children: [
                      Text(_making ? 'MAKING IT SMALL' : 'PICTURE UP TO ${Board.I.who.toUpperCase().replaceFirst('THE ', '')}', style: T.silk),
                      const SizedBox(width: 10),
                      Expanded(
                        child: ClipRRect(
                          borderRadius: BorderRadius.circular(2),
                          child: LinearProgressIndicator(value: _making ? null : ch.picUp, minHeight: 3, color: C.accent, backgroundColor: C.silkLine),
                        ),
                      ),
                    ],
                  ),
                ),
              CarFoot(
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    Container(
                      margin: const EdgeInsets.only(top: 8),
                      decoration: const BoxDecoration(border: Border(top: BorderSide(color: C.silkLine))),
                      padding: const EdgeInsets.fromLTRB(4, 6, 6, 8),
                      child: Row(
                        crossAxisAlignment: CrossAxisAlignment.end,
                        children: [
                          IconButton(
                            key: const ValueKey('chat-emoji'),
                            tooltip: desktopApp ? 'Emoji' : null,
                            icon: Icon(_emoji ? Ph.keyboard : Ph.smiley, color: off ? C.off : (_emoji ? C.accent : C.silk)),
                            onPressed: off
                                ? null
                                : () {
                                    setState(() {
                                      _emoji = !_emoji;
                                      if (_emoji) _emojiKey = GlobalKey();
                                    });
                                    if (_emoji) {
                                      _focus.unfocus();
                                    } else {
                                      _focus.requestFocus();
                                    }
                                  },
                          ),
                          IconButton(
                            key: const ValueKey('chat-pic'),
                            tooltip: desktopApp ? 'Send a picture' : null,
                            icon: Icon(Ph.image, color: off || busy ? C.off : C.silk),
                            onPressed: off || busy ? null : () => unawaited(_picture()),
                          ),
                          Expanded(
                            child: TextField(
                              key: const ValueKey('chat-text'),
                              controller: _text,
                              focusNode: _focus,
                              enabled: !off,
                              style: T.row.copyWith(fontWeight: FontWeight.w400),
                              // wraps to five lines; Enter (the phone keyboard's send) sends, a newline
                              // never typed
                              minLines: 1,
                              maxLines: low ? 2 : 5,
                              keyboardType: TextInputType.text,
                              textInputAction: TextInputAction.send,
                              onSubmitted: (_) => unawaited(_send()),
                              onEditingComplete: () {}, // the field keeps the focus (a phone its keyboard) after a send
                              onTap: () {
                                if (_emoji) setState(() => _emoji = false);
                              },
                              decoration: InputDecoration(
                                hintText: 'Message ${chatName(c)}',
                                suffixText: bytes > 0 ? '$bytes/${TalkChat.textMax}' : null,
                                suffixStyle: T.silk.copyWith(color: over ? C.red : C.faint),
                              ),
                            ),
                          ),
                          const SizedBox(width: 2),
                          if (talkable && bytes == 0 && !off)
                            _MicHere(c, can: canTalk, why: why)
                          else
                            IconButton(
                              key: const ValueKey('chat-send'),
                              tooltip: desktopApp ? 'Send' : null,
                              icon: Icon(PhF.paperPlaneRight, color: off || over || bytes == 0 ? C.off : C.accent),
                              onPressed: off || over || bytes == 0 ? null : () => unawaited(_send()),
                            ),
                        ],
                      ),
                    ),
                    if (_emoji && !off)
                      SizedBox(
                        key: const ValueKey('chat-emoji-panel'),
                        height: emojiH,
                        child: emoji,
                      ),
                  ],
                ),
              ),
            ],
          );
        },
      );
    },
  );
}

class _Note extends StatelessWidget {
  const _Note(this.text, this.color, {super.key, this.onTap});
  final String text;
  final Color color;
  final VoidCallback? onTap;

  @override
  Widget build(BuildContext context) => InkWell(
    onTap: onTap,
    child: Padding(
      padding: const EdgeInsets.fromLTRB(18, 8, 18, 0),
      child: Text(text, style: T.meta.copyWith(color: color)),
    ),
  );
}

/// The thread's head: back (a phone), the ring, the name and what it is, the key and the timer.
class _Head extends StatelessWidget {
  const _Head(this.c, {required this.onBack, required this.onInfo});
  final ChatConv c;
  final VoidCallback? onBack;
  final VoidCallback onInfo;

  @override
  Widget build(BuildContext context) => Padding(
    padding: EdgeInsets.fromLTRB(onBack == null ? 16 : 4, 8, 12, 8),
    child: Row(
      children: [
        if (onBack != null) IconButton(key: const ValueKey('chat-back'), icon: const Icon(Ph.arrowLeft, color: C.text), onPressed: onBack),
        Expanded(
          child: InkWell(
            key: const ValueKey('chat-head'),
            onTap: onInfo,
            borderRadius: BorderRadius.circular(3),
            child: Padding(
              padding: const EdgeInsets.symmetric(vertical: 2, horizontal: 2),
              child: Row(
                children: [
                  ChatAvatar(c, size: 40),
                  const SizedBox(width: 12),
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Text(chatName(c), style: T.h2),
                        const SizedBox(height: 2),
                        Text(chatSub(c), style: T.meta),
                      ],
                    ),
                  ),
                ],
              ),
            ),
          ),
        ),
        const SizedBox(width: 8),
        Wrap(
          spacing: 6,
          runSpacing: 4,
          crossAxisAlignment: WrapCrossAlignment.center,
          children: [ChatKeyTag(c), if (c.timer > 0) ChatTimerTag(c.timer)],
        ),
      ],
    ),
  );
}

/// The messages, newest at the bottom: a day's line where the day changes, a sender's run under
/// one name.
class _Messages extends StatelessWidget {
  const _Messages(this.ch, this.c);
  final TalkChat ch;
  final ChatConv c;

  @override
  Widget build(BuildContext context) {
    final list = ch.thread(c.id);
    if (list.isEmpty) {
      return Center(
        child: Padding(
          padding: const EdgeInsets.all(28),
          child: Text(
            c.fleet
                ? 'Messages here go to every board on the mesh.'
                : c.group
                ? 'Messages here go to the group\'s members.'
                : 'Messages here go to ${chatName(c)} alone.',
            textAlign: TextAlign.center,
            style: T.meta.copyWith(height: 1.5),
          ),
        ),
      );
    }
    return LayoutBuilder(
      builder: (context, box) {
        final w = math.min((box.maxWidth - 24) * 0.78, 520.0);
        // the rows, newest first (the list grows up from the bottom)
        final rows = <Widget>[];
        for (var i = list.length - 1; i >= 0; i--) {
          final m = list[i], prev = i > 0 ? list[i - 1] : null, next = i + 1 < list.length ? list[i + 1] : null;
          final day = _day(m.t);
          final firstOfDay = prev == null || _day(prev.t) != day;
          final runStart = firstOfDay || prev.note || m.note || prev.from != m.from || m.t - prev.t > 180;
          final runEnd = next == null || next.note || m.note || next.from != m.from || next.t - m.t > 180 || _day(next.t) != day;
          rows.add(m.note ? _NoteLine(m) : _Bubble(m, c, first: runStart, last: runEnd, maxWidth: w));
          if (firstOfDay) rows.add(_DayLine(m.t));
        }
        return ListView(key: const ValueKey('chat-list'), reverse: true, padding: const EdgeInsets.fromLTRB(12, 8, 12, 8), children: rows);
      },
    );
  }

  static String _day(double t) => DateFormat('yyyy-MM-dd').format(DateTime.fromMillisecondsSinceEpoch((t * 1000).round()));
}

/// A day's line: TODAY, YESTERDAY or its date, on a hairline.
class _DayLine extends StatelessWidget {
  const _DayLine(this.t);
  final double t;

  @override
  Widget build(BuildContext context) {
    final d = DateTime.fromMillisecondsSinceEpoch((t * 1000).round()), now = timeNow();
    final today = DateTime(now.year, now.month, now.day), that = DateTime(d.year, d.month, d.day);
    final ago = today.difference(that).inDays;
    final label = ago == 0 ? 'TODAY' : ago == 1 ? 'YESTERDAY' : DateFormat(d.year == now.year ? 'EEE d MMM' : 'd MMM yyyy').format(d).toUpperCase();
    return Padding(
      padding: const EdgeInsets.symmetric(vertical: 10),
      child: Row(
        children: [
          Expanded(child: Container(height: 1, color: C.silkLine)),
          Padding(padding: const EdgeInsets.symmetric(horizontal: 10), child: Text(label, style: T.silk)),
          Expanded(child: Container(height: 1, color: C.silkLine)),
        ],
      ),
    );
  }
}

/// A line of the conversation's own: a group named, someone added, a timer set.
class _NoteLine extends StatelessWidget {
  const _NoteLine(this.m);
  final ChatMsg m;

  @override
  Widget build(BuildContext context) {
    if (m.text.isEmpty) return const SizedBox.shrink();
    final at = DateFormat('HH:mm').format(DateTime.fromMillisecondsSinceEpoch((m.t * 1000).round()));
    return Padding(
      padding: const EdgeInsets.symmetric(vertical: 6, horizontal: 24),
      child: Text('${chatNoteText(m.text)}  $at', textAlign: TextAlign.center, style: T.meta.copyWith(color: C.silk)),
    );
  }
}

class _Bubble extends StatelessWidget {
  const _Bubble(this.m, this.c, {required this.first, required this.last, this.maxWidth = 360});
  final ChatMsg m;
  final ChatConv c;
  final bool first, last;
  final double maxWidth;

  @override
  Widget build(BuildContext context) {
    final at = DateFormat('HH:mm').format(DateTime.fromMillisecondsSinceEpoch((m.t * 1000).round()));
    final file = m.pic == null ? null : TalkChat.I.picFile(m.pic!);
    final hasPic = file != null && file.existsSync();
    // a sender's name over a run in the fleet's room and a group (a direct message has one sender)
    final name = !m.mine && first && !c.dm ? talkerName(m.from) : null;
    final edge = m.failed != null ? C.red.withValues(alpha: 0.6) : (m.mine ? C.accent.withValues(alpha: 0.5) : C.silkLine);
    final fill = m.mine ? C.accent.withValues(alpha: 0.09) : C.panel;
    final r = Radius.circular(first ? 6 : 2), rl = Radius.circular(last ? 6 : 2);
    final shape = m.mine
        ? BorderRadius.only(topLeft: const Radius.circular(6), bottomLeft: const Radius.circular(6), topRight: r, bottomRight: rl)
        : BorderRadius.only(topRight: const Radius.circular(6), bottomRight: const Radius.circular(6), topLeft: r, bottomLeft: rl);
    // in a private conversation, what came under the fleet key alone (before its key, or from a
    // board with none) is marked: every board of the fleet could read it
    final fleetOnly = !c.fleet && !m.sealed && !m.waiting && TalkChat.I.sealOf(c) == ChatSeal.own;
    final foot = Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        if (fleetOnly) ...[Icon(Ph.lockSimple, key: ValueKey('chat-fleet-only-${m.mid}'), size: 11, color: C.amber), const SizedBox(width: 3)],
        if (m.timer > 0) ...[const Icon(Ph.timer, size: 11, color: C.violet), const SizedBox(width: 3)],
        if (m.waiting) ...[Text('WAITING FOR KEY', style: T.silk.copyWith(fontSize: 10, color: C.amber)), const SizedBox(width: 6)],
        if (m.failed != null) ...[Text('NOT SENT', key: ValueKey('chat-not-sent-${m.mid}'), style: T.silk.copyWith(fontSize: 10, color: C.red)), const SizedBox(width: 6)],
        Text(at, style: T.silk.copyWith(fontSize: 10, color: C.faint)),
        if (m.waiting) ...[
          const SizedBox(width: 4),
          const Icon(Ph.clockCountdown, key: ValueKey('chat-waiting'), size: 13, color: C.amber),
        ] else if (m.failed != null) ...[
          const SizedBox(width: 4),
          const Icon(Ph.warningCircle, size: 13, color: C.red),
        ] else if (m.mine && m.voice == 0) ...[
          // (an over has no receipts: it went out live)
          const SizedBox(width: 4),
          Icon(m.acks.isEmpty ? Ph.check : Ph.checks, key: ValueKey('chat-tick-${m.mid}'), size: 13, color: m.acks.isEmpty ? C.faint : C.green),
        ],
      ],
    );
    return Align(
      alignment: m.mine ? Alignment.centerRight : Alignment.centerLeft,
      child: Padding(
        padding: EdgeInsets.only(top: first ? 8 : 2),
        child: ConstrainedBox(
          constraints: BoxConstraints(maxWidth: maxWidth),
          child: GestureDetector(
            onLongPress: () => unawaited(_details(context)),
            onSecondaryTap: () => unawaited(_details(context)),
            child: Container(
              padding: hasPic ? const EdgeInsets.fromLTRB(4, 4, 4, 6) : const EdgeInsets.fromLTRB(11, 7, 11, 6),
              decoration: BoxDecoration(color: fill, borderRadius: shape, border: Border.all(color: edge)),
              child: Column(
                crossAxisAlignment: m.mine ? CrossAxisAlignment.end : CrossAxisAlignment.start,
                mainAxisSize: MainAxisSize.min,
                children: [
                  if (name != null)
                    Padding(
                      padding: EdgeInsets.fromLTRB(hasPic ? 7 : 0, hasPic ? 3 : 0, 0, 3),
                      child: Text(name, style: T.meta.copyWith(color: C.hue((int.tryParse(m.from, radix: 16) ?? 0) % 360), fontWeight: FontWeight.w600)),
                    ),
                  if (m.lost)
                    Row(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        const Icon(Ph.imageBroken, size: 16, color: C.amber),
                        const SizedBox(width: 6),
                        Flexible(child: Text('A picture that did not come through', style: T.body.copyWith(color: C.amber))),
                      ],
                    )
                  else if (hasPic)
                    _Picture(file, who: m.mine ? 'You' : talkerName(m.from), maxWidth: maxWidth - 8)
                  else if (m.voice > 0)
                    _VoiceLine(m)
                  else if (m.pic != null || (m.text.isEmpty && m.mine))
                    Text('A picture', style: T.body)
                  else
                    SelectableText(m.text, style: T.body.copyWith(color: C.text, fontSize: 15, height: 1.35)),
                  const SizedBox(height: 3),
                  Padding(padding: EdgeInsets.symmetric(horizontal: hasPic ? 6 : 0), child: foot),
                ],
              ),
            ),
          ),
        ),
      ),
    );
  }

  /// Who has it, when, how strong: a sheet.
  Future<void> _details(BuildContext context) => showSheet<void>(
    context: context,
    backgroundColor: C.panel,
    builder: (d) {
      final when = DateFormat('EEE d MMM yyyy  HH:mm:ss').format(DateTime.fromMillisecondsSinceEpoch((m.t * 1000).round()));
      return SafeArea(
        child: Padding(
          padding: const EdgeInsets.fromLTRB(20, 18, 20, 20),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(m.mine ? 'SENT' : 'FROM ${talkerName(m.from).toUpperCase()}', style: T.label),
              const SizedBox(height: 8),
              Text(when, style: T.body),
              if (!m.mine && m.rssi != 0) ...[const SizedBox(height: 4), Text('Heard at ${m.rssi} dBm', style: T.body)],
              if (m.timer > 0) ...[const SizedBox(height: 4), Text('Disappears ${chatTimerNames[m.timer]} after ${m.mine ? 'it was sent' : 'it was read'}', style: T.body.copyWith(color: C.violet))],
              const SizedBox(height: 14),
              Text('SEALED', style: T.label),
              const SizedBox(height: 6),
              Text(
                m.failed != null
                    ? chatNotSent(m, c)
                    : m.waiting
                    ? "Not sent yet: it goes once ${c.group ? "the group's key is made and handed to its members" : "${chatName(c)}'s key reaches your board"}."
                    : m.sealed
                    ? "Under this conversation's own key: only ${c.group ? "its members' boards" : 'your two boards'} can open it."
                    : c.fleet
                    ? 'Under the fleet key: every board of the fleet can read it.'
                    : 'Under the fleet key alone: every board of the fleet could read it.',
                key: const ValueKey('chat-sealed-what'),
                style: T.body,
              ),
              if (m.waiting) ...[
                const SizedBox(height: 10),
                Align(
                  alignment: Alignment.centerRight,
                  child: TextButton.icon(
                    key: const ValueKey('chat-unwait'),
                    icon: const Icon(Ph.xCircle, size: 16),
                    label: const Text("Don't send it"),
                    onPressed: () {
                      TalkChat.I.unwait(m);
                      Navigator.pop(d);
                    },
                  ),
                ),
              ],
              if (m.failed != null) ...[
                const SizedBox(height: 10),
                Align(
                  alignment: Alignment.centerRight,
                  child: TextButton.icon(
                    key: const ValueKey('chat-again'),
                    icon: const Icon(Ph.arrowClockwise, size: 16),
                    label: const Text('Send again'),
                    onPressed: () {
                      Navigator.pop(d);
                      unawaited(TalkChat.I.again(m));
                    },
                  ),
                ),
              ],
              if (m.mine && !m.waiting && m.failed == null) ...[
                const SizedBox(height: 14),
                Text('HAS IT', style: T.label),
                const SizedBox(height: 6),
                Text(m.acks.isEmpty ? 'No board has said so yet' : [for (final a in m.acks) talkerName(a)].join(', '), style: T.body),
              ],
              if (!m.note && m.pic == null && m.text.isNotEmpty) ...[
                const SizedBox(height: 14),
                Align(
                  alignment: Alignment.centerRight,
                  child: TextButton.icon(
                    icon: const Icon(Ph.copy, size: 16),
                    label: const Text('Copy'),
                    onPressed: () {
                      unawaited(Clipboard.setData(ClipboardData(text: m.text)));
                      Navigator.pop(d);
                    },
                  ),
                ),
              ],
            ],
          ),
        ),
      );
    },
  );
}

/// What the thread's voice is doing: your over in it on the air (or the floor someone else's),
/// one of its nodes talking in it, or the board's word against the last press here.
Widget? _voiceStrip(ChatConv c) {
  final t = Talk.I;
  (String, Color, IconData)? say;
  if (t.pressConv == c.id) {
    if (CarScreen.I.cast) {
      say = (t.state == 'tx' ? 'ON THE AIR · TAP TO STOP' : 'GETTING THE FLOOR · TAP TO STOP', C.red, PhF.stop);
    } else if (t.state == 'busy' || t.refused) {
      say = ('BUSY: ${t.peer.isEmpty ? 'another' : talkerName(t.peer)} has the floor. Let go and press again', C.amber, Ph.hand);
    } else if (t.state == 'tx') {
      say = ('ON THE AIR: to ${chatName(c)}', C.red, PhF.microphone);
    } else if (t.note.isNotEmpty) {
      say = (t.note, C.amber, Ph.warning);
    } else {
      say = ('GETTING THE FLOOR', C.silk, Ph.microphone);
    }
  } else if (t.rxConv == c.id && t.rxId.isNotEmpty) {
    say = ('${talkerName(t.rxId)} IS TALKING', C.green, Ph.speakerHigh);
  } else if (t.lastConv == c.id && t.note.isNotEmpty) {
    say = (t.note, C.amber, Ph.warning);
  }
  if (say == null) return null;
  final (text, color, icon) = say;
  return Padding(
    key: const ValueKey('chat-voice-strip'),
    padding: const EdgeInsets.fromLTRB(16, 8, 16, 0),
    child: Row(
      children: [
        Icon(icon, size: 15, color: color),
        const SizedBox(width: 8),
        Expanded(child: Text(text, style: T.meta.copyWith(color: color, fontWeight: FontWeight.w600, height: 1.35))),
      ],
    ),
  );
}

/// The thread's hold-to-talk, where send is while nothing is typed: held, the over talks in the
/// conversation (red on the air, amber when the floor is another's); greyed when it cannot ([why]).
class _MicHere extends StatelessWidget {
  const _MicHere(this.c, {required this.can, required this.why});
  final ChatConv c;
  final bool can;
  final String why;

  @override
  Widget build(BuildContext context) {
    final t = Talk.I;
    final held = t.pressConv == c.id;
    final busy = held && (t.state == 'busy' || t.refused);
    final col = !can && !held ? C.off : (busy ? C.amber : (held ? C.red : C.accent));
    final button = TalkPress(
        key: const ValueKey('chat-talk'),
        conversation: c.id,
        disabledReason: can ? null : why,
        child: SizedBox(
          width: 48,
          height: 48,
          child: Center(
            child: Container(
              width: 38,
              height: 38,
              decoration: BoxDecoration(shape: BoxShape.circle, color: held ? col : null, border: Border.all(color: col, width: 1.6)),
              child: Icon(held ? (CarScreen.I.cast ? PhF.stop : PhF.microphone) : Ph.microphone, size: 20, color: held ? C.bg : col),
            ),
          ),
        ),
      );
    // a computer's pointer: what it does on hover (a phone's long press is the press itself)
    return desktopApp ? Tooltip(message: can ? 'Hold to talk' : why, child: button) : button;
  }
}

/// A voice message: play (its sound kept here) or stop, the length.
class _VoiceLine extends StatelessWidget {
  const _VoiceLine(this.m);
  final ChatMsg m;

  @override
  Widget build(BuildContext context) {
    final t = Talk.I;
    final f = m.clip == null ? null : TalkChat.I.picFile(m.clip!);
    final can = f != null && t.here;
    final on = t.playingClip == m.key;
    return Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        InkWell(
          key: ValueKey('chat-voice-${m.mid}'),
          customBorder: const CircleBorder(),
          onTap: !can ? null : () => on ? t.stopPlaying() : unawaited(t.playClip(f.path, m.key)),
          child: Container(
            width: 34,
            height: 34,
            alignment: Alignment.center,
            decoration: BoxDecoration(shape: BoxShape.circle, color: can ? (on ? C.red : C.accent) : C.silkLine),
            child: Icon(on ? PhF.stop : PhF.play, size: 15, color: can ? C.bg : C.faint),
          ),
        ),
        const SizedBox(width: 10),
        Icon(Ph.waveform, size: 20, color: m.mine ? C.accent : C.soft),
        const SizedBox(width: 6),
        Text(voiceLen(m.voice), style: T.body.copyWith(color: C.text, fontFeatures: const [FontFeature.tabularFigures()])),
      ],
    );
  }
}

/// A picture in a message: as wide as the message lets it be, a tap shows it whole.
class _Picture extends StatelessWidget {
  const _Picture(this.file, {required this.who, required this.maxWidth});
  final File file;
  final String who;
  final double maxWidth;

  @override
  Widget build(BuildContext context) => GestureDetector(
    onTap: () => unawaited(_open(context)),
    child: ClipRRect(
      borderRadius: BorderRadius.circular(3),
      child: ConstrainedBox(
        constraints: BoxConstraints(maxWidth: math.min(maxWidth, 320), maxHeight: 320),
        child: Image.file(
          file,
          fit: BoxFit.contain,
          filterQuality: FilterQuality.medium,
          gaplessPlayback: true,
          // its room kept while it loads: no jump in the list, and a tap lands
          frameBuilder: (context, child, frame, sync) =>
              frame == null && !sync ? const SizedBox(width: 160, height: 120, child: ColoredBox(color: C.bg)) : child,
        ),
      ),
    ),
  );

  Future<void> _open(BuildContext context) => showDialog<void>(
    context: context,
    builder: (d) => Dialog(
      backgroundColor: C.bg,
      insetPadding: const EdgeInsets.all(12),
      shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(3), side: const BorderSide(color: C.silkLine)),
      child: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          Flexible(child: InteractiveViewer(maxScale: 6, child: Image.file(file, fit: BoxFit.contain, filterQuality: FilterQuality.high))),
          Row(
            mainAxisAlignment: MainAxisAlignment.end,
            children: [
              TextButton.icon(
                key: const ValueKey('chat-pic-share'),
                icon: const Icon(Ph.shareNetwork, size: 18),
                label: Text(defaultTargetPlatform == TargetPlatform.linux ? 'Save' : 'Share'),
                onPressed: () => unawaited(shareFile(file.path, subject: 'A picture from $who', sub: 'Chat')),
              ),
              TextButton(onPressed: () => Navigator.pop(d), child: const Text('Close')),
            ],
          ),
        ],
      ),
    ),
  );
}
