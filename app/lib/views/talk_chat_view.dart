// Talk > Chat: the conversations with the board here (data/talk_chat.dart). The fleet's room
// first, then each direct message and group, the latest first, as an inbox: its picture, its
// name, its last message, when, and how many are unread; the compose button floats at its foot. A tap opens its thread (chat_thread_view.dart): on a
// phone in its own page, on a wide window beside the list. A long press (a right-click on a
// computer) opens its sheet: delete it here (the fleet's room: clear it), leave a group this node
// is in. Tapping in the sheet is the one step: nothing is asked after. New starts a direct
// message (a node of the fleet) or a group (its name, icon, colour and members).
import 'dart:async';

import 'package:flutter/material.dart';
import 'package:intl/intl.dart' show DateFormat;

import '../data/blue_modes.dart' show Board;
import '../data/car_screen.dart' show CarScreen;
import '../data/desk.dart' show thisMachine;
import '../data/steady.dart';
import '../data/talk.dart';
import '../data/talk_chat.dart';
import '../data/usb_link.dart' show boardLinks;
import '../main.dart' show BarPage;
import '../theme.dart';
import 'car_view.dart' show CarAlert, CarPage;
import 'chat_info_view.dart';
import 'chat_style.dart';
import 'chat_thread_view.dart';
import 'feed_view.dart' show linkEmpty;
import 'talk_view.dart' show talkerName;

/// A window this wide shows the list and a thread side by side.
const chatTwoPaneWidth = 860.0;

class TalkChatView extends StatefulWidget {
  const TalkChatView({super.key, this.lead = const []});

  /// What stands over the conversations on a car's low, wide screen (Voice | Chat).
  final List<Widget> lead;

  @override
  State<TalkChatView> createState() => _TalkChatViewState();
}

class _TalkChatViewState extends State<TalkChatView> {
  /// The thread open beside the list (a wide window).
  String? _open;

  @override
  void initState() {
    super.initState();
    // the board's last few messages and its groups again, and its seal (the talk line says it)
    WidgetsBinding.instance.addPostFrameCallback((_) {
      unawaited(TalkChat.I.refresh());
      if (Board.I.attached) unawaited(Talk.I.ask('talk'));
    });
  }

  void _openThread(String id, {required bool wide}) {
    if (wide) {
      setState(() => _open = id);
      return;
    }
    unawaited(
      Navigator.of(context).push(
        MaterialPageRoute<void>(
          builder: (r) {
            MediaQuery.sizeOf(r); // (car mode switched meanwhile: built again)
            if (!CarScreen.I.on) return Scaffold(body: SafeArea(child: ChatThreadView(id, onBack: () => Navigator.of(r).pop())));
            // a radio built upright: its keys along the bottom, as on any other page
            return Scaffold(
              resizeToAvoidBottomInset: false,
              body: CarPage(
                onBack: () => Navigator.of(r).maybePop(),
                child: SafeArea(bottom: false, child: CarAlert(child: ChatThreadView(id))),
              ),
            );
          },
        ),
      ),
    );
  }

  Future<void> _new({required bool wide}) async {
    final what = await showSheet<int>(
      context: context,
      backgroundColor: C.panel,
      builder: (d) => SafeArea(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            ListTile(
              key: const ValueKey('chat-new-dm'),
              leading: Icon(Ph.chatCircleText, color: C.accent),
              title: Text('A direct message', style: T.row),
              subtitle: Text('To one node of the fleet', style: T.meta),
              onTap: () => Navigator.pop(d, 0),
            ),
            ListTile(
              key: const ValueKey('chat-new-group'),
              leading: Icon(Ph.usersThree, color: C.accent),
              title: Text('A new group', style: T.row),
              subtitle: Text('Nodes you pick, with a name and an icon', style: T.meta),
              onTap: () => Navigator.pop(d, 1),
            ),
          ],
        ),
      ),
    );
    if (!mounted || what == null) return;
    if (what == 0) {
      final n = await pickNodes(context, title: 'A message to');
      if (n == null || n.isEmpty || !mounted) return;
      _openThread(TalkChat.I.dmWith(n.single).id, wide: wide);
      return;
    }
    final g = await Navigator.of(context).push<String>(MaterialPageRoute(builder: (_) => const ChatNewGroup()));
    if (g != null && mounted) _openThread(g, wide: wide);
  }

  /// Conversation [c]'s sheet (a long press, a right-click): what it says, done.
  Future<void> _hold(ChatConv c) async {
    final what = await _sheet(context, c);
    if (!mounted || what == null) return;
    if (what == _Act.leave) {
      await TalkChat.I.leave(c);
    } else {
      await TalkChat.I.forget(c); // (one open beside the list closes: build)
    }
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([TalkChat.I, Board.I]),
    builder: (context, _) {
      // the thread beside the list closes once its conversation is deleted (here, on its info page)
      final o = _open == null ? null : TalkChat.I.convs[_open!];
      if (o == null || o.hidden) _open = null;
      if (!Board.I.attached && TalkChat.I.msgs.isEmpty) {
        return carLead(
          context,
          widget.lead,
          linkEmpty(context, 'No board on $thisMachine', 'Connect a Recon or an OUI SPY over $boardLinks: chat goes out over its radio.', icon: Ph.chatsCircle),
        );
      }
      // a car's low, wide screen: the conversations in the column, one always open beside them
      if (CarSplit.of(context)) {
        final ch = TalkChat.I, convs = ch.ordered;
        final open = _open ?? convs.firstOrNull?.id;
        return CarSplit(
          side: [
            ...widget.lead,
            if (ch.supported == false) Text("${Board.I.whoCap}'s firmware has no CHAT yet: update it under Fleet > Firmware.", style: T.meta.copyWith(color: C.amber)),
            for (final c in convs) _Row(c, on: c.id == open, onTap: () => _openThread(c.id, wide: true), onHold: () => unawaited(_hold(c))),
            Btn('New', key: const ValueKey('chat-new'), icon: Ph.notePencil, expand: true, onTap: () => unawaited(_new(wide: true))),
          ],
          child: open == null ? const SizedBox.shrink() : ChatThreadView(open, key: ValueKey('thread-$open')),
        );
      }
      return LayoutBuilder(
        builder: (context, box) {
          final wide = box.maxWidth >= chatTwoPaneWidth;
          final list = _List(
            open: wide ? _open : null,
            onOpen: (id) => _openThread(id, wide: wide),
            onHold: (c) => unawaited(_hold(c)),
            onNew: () => unawaited(_new(wide: wide)),
          );
          if (!wide) return list;
          return Row(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              SizedBox(width: 360, child: list),
              const VerticalDivider(width: 1, color: C.silkLine),
              Expanded(
                child: _open == null
                    ? Center(child: Text('Pick a conversation, or start a new one.', style: T.meta))
                    : ChatThreadView(_open!, key: ValueKey('thread-$_open')),
              ),
            ],
          );
        },
      );
    },
  );
}

/// The conversations as an inbox: full-width rows (no card, no heading), the fleet's room first,
/// a hairline between rows past the pictures, and the compose button floating at the foot.
class _List extends StatelessWidget {
  const _List({required this.open, required this.onOpen, required this.onHold, required this.onNew});
  final String? open;
  final ValueChanged<String> onOpen;
  final ValueChanged<ChatConv> onHold;
  final VoidCallback onNew;

  @override
  Widget build(BuildContext context) {
    final ch = TalkChat.I;
    final convs = ch.ordered;
    return Stack(
      children: [
        ListView(
          key: const ValueKey('chat-convs'),
          padding: const EdgeInsets.only(top: 6, bottom: 96), // (the last row clear of the compose button)
          children: [
            if (ch.supported == false)
              Padding(
                padding: const EdgeInsets.fromLTRB(18, 8, 18, 10),
                child: Text("${Board.I.whoCap}'s firmware has no CHAT yet: update it under Fleet > Firmware.", style: T.meta.copyWith(color: C.amber)),
              ),
            for (var i = 0; i < convs.length; i++) ...[
              if (i > 0) const Divider(height: 1, thickness: 1, indent: _Row.textLeft, color: C.line),
              _Row(convs[i], on: convs[i].id == open, onTap: () => onOpen(convs[i].id), onHold: () => onHold(convs[i])),
            ],
          ],
        ),
        Positioned(right: 16, bottom: 16, child: _Compose(onTap: onNew)),
      ],
    );
  }
}

/// New: a direct message or a group started. A round button in the accent, floating at the
/// list's foot; flat (no shadow, no glow).
class _Compose extends StatelessWidget {
  const _Compose({required this.onTap});
  final VoidCallback onTap;

  @override
  Widget build(BuildContext context) => Tooltip(
    message: 'New conversation',
    child: Material(
      color: C.accent,
      shape: const CircleBorder(),
      child: InkWell(
        key: const ValueKey('chat-new'),
        customBorder: const CircleBorder(),
        onTap: onTap,
        child: const SizedBox(width: 56, height: 56, child: Icon(PhF.notePencil, size: 24, color: C.bg)),
      ),
    ),
  );
}

/// A conversation in the list: its picture, its name (never cut), when, its last message (two
/// lines at most), how many are unread. A long press (a right-click) opens its sheet.
class _Row extends StatelessWidget {
  const _Row(this.c, {required this.on, required this.onTap, required this.onHold});
  final ChatConv c;
  final bool on;
  final VoidCallback onTap, onHold;

  static const pic = 52.0;

  /// Where a row's text starts (the hairline between rows starts there too).
  static const textLeft = 16 + pic + 14;

  @override
  Widget build(BuildContext context) {
    final last = TalkChat.I.last(c.id);
    final unread = c.unread;
    if (CarSide.of(context)) return _key(last);
    return Material(
      color: on ? C.panel2 : Colors.transparent,
      child: InkWell(
        key: ValueKey('chat-conv-${c.id}'),
        onTap: onTap,
        onLongPress: onHold,
        onSecondaryTap: onHold,
        child: Padding(
          padding: const EdgeInsets.fromLTRB(16, 11, 16, 11),
          child: Row(
            children: [
              ChatAvatar(c, size: pic),
              const SizedBox(width: textLeft - 16 - pic),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Row(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Expanded(
                          child: Text.rich(
                            TextSpan(
                              children: [
                                TextSpan(text: chatName(c)),
                                if (c.timer > 0)
                                  const WidgetSpan(
                                    alignment: PlaceholderAlignment.middle,
                                    child: Padding(padding: EdgeInsets.only(left: 6), child: Icon(Ph.timer, size: 14, color: C.violet)),
                                  ),
                              ],
                            ),
                            style: T.row.copyWith(fontSize: 16, fontWeight: unread > 0 ? FontWeight.w700 : FontWeight.w600, height: 1.25),
                          ),
                        ),
                        if (last != null) ...[
                          const SizedBox(width: 10),
                          Padding(
                            padding: const EdgeInsets.only(top: 2),
                            child: Text(_when(last.t), style: T.meta.copyWith(fontSize: 12, color: unread > 0 ? C.accent : C.faint)),
                          ),
                        ],
                      ],
                    ),
                    const SizedBox(height: 3),
                    Row(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Expanded(
                          child: Text(
                            _preview(c, last),
                            maxLines: 2,
                            overflow: TextOverflow.ellipsis,
                            style: T.body.copyWith(fontSize: 14, color: unread > 0 ? C.soft : C.muted, height: 1.35),
                          ),
                        ),
                        if (unread > 0) ...[const SizedBox(width: 10), Padding(padding: const EdgeInsets.only(top: 1), child: ChatUnread(unread))],
                      ],
                    ),
                  ],
                ),
              ),
            ],
          ),
        ),
      ),
    );
  }

  /// In a car's column: a key with its picture, its name whole, when, and how many are unread.
  Widget _key(ChatMsg? last) => Material(
    color: on ? C.accent.withValues(alpha: 0.1) : C.bg.withValues(alpha: 0.72),
    shape: RoundedRectangleBorder(
      borderRadius: BorderRadius.circular(3),
      side: BorderSide(color: on ? C.accent.withValues(alpha: 0.75) : C.silkLine),
    ),
    clipBehavior: Clip.antiAlias,
    child: InkWell(
      key: ValueKey('chat-conv-${c.id}'),
      onTap: onTap,
      onLongPress: onHold,
      child: Padding(
        padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 7),
        child: Row(
          children: [
            ChatAvatar(c, size: 34),
            const SizedBox(width: 9),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(chatName(c), style: T.row.copyWith(fontSize: 14, fontWeight: c.unread > 0 ? FontWeight.w700 : FontWeight.w600, height: 1.2)),
                  if (last != null) Text(_when(last.t), style: T.meta.copyWith(fontSize: 11, color: c.unread > 0 ? C.accent : C.muted)),
                ],
              ),
            ),
            if (c.unread > 0) ...[const SizedBox(width: 6), ChatUnread(c.unread)],
          ],
        ),
      ),
    ),
  );

  static String _preview(ChatConv c, ChatMsg? m) {
    if (m == null) return c.fleet ? 'Everyone on the mesh' : (c.group ? chatWhat(c) : 'No messages yet');
    if (m.note) return chatNoteText(m.text);
    final what = m.voice > 0 ? voiceText(m) : (m.lost ? 'A picture that did not come through' : (m.pic != null || (m.text.isEmpty && m.mine) ? 'Picture' : m.text));
    if (m.mine) return 'You: $what';
    return c.dm ? what : '${talkerName(m.from)}: $what';
  }

  static String _when(double t) {
    final d = DateTime.fromMillisecondsSinceEpoch((t * 1000).round()), now = timeNow();
    final days = DateTime(now.year, now.month, now.day).difference(DateTime(d.year, d.month, d.day)).inDays;
    if (days == 0) return DateFormat('HH:mm').format(d);
    if (days == 1) return 'Yesterday';
    if (days < 7) return DateFormat('EEE').format(d);
    return DateFormat(d.year == now.year ? 'd MMM' : 'd MMM yyyy').format(d);
  }
}

/// What a conversation's sheet does.
enum _Act { leave, delete }

/// Conversation [c]'s sheet: which one it is (its picture, its name), then leaving a group this node
/// is in (greyed with no board: leaving goes out over its radio) and deleting it here (the
/// fleet's room: clearing it), each saying what it does.
Future<_Act?> _sheet(BuildContext context, ChatConv c) => showSheet<_Act>(
  context: context,
  backgroundColor: C.panel,
  builder: (d) {
    final attached = Board.I.attached;
    Widget act(_Act a, String key, IconData icon, String title, String what, {bool on = true}) => ListTile(
      key: ValueKey(key),
      enabled: on,
      leading: Icon(icon, color: on ? C.red : C.faint),
      title: Text(title, style: T.row.copyWith(color: on ? C.red : C.faint)),
      subtitle: Text(what, style: T.meta.copyWith(height: 1.4)),
      onTap: () => Navigator.pop(d, a),
    );
    return SafeArea(
      child: Column(
        key: const ValueKey('chat-sheet'),
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 2, 16, 12),
            child: Row(
              children: [
                ChatAvatar(c, size: 40),
                const SizedBox(width: 12),
                Expanded(
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(chatName(c), style: T.row.copyWith(fontSize: 16, fontWeight: FontWeight.w600)),
                      const SizedBox(height: 2),
                      Text(chatSub(c), style: T.meta),
                    ],
                  ),
                ),
              ],
            ),
          ),
          const Divider(height: 1, color: C.silkLine),
          if (c.group && !c.left)
            act(
              _Act.leave,
              'chat-sheet-leave',
              Ph.signOut,
              'Leave the group',
              attached ? 'Its members are told you left. Its messages stay here.' : 'Connect your board: leaving goes out over its radio.',
              on: attached,
            ),
          act(_Act.delete, c.fleet ? 'chat-sheet-clear' : 'chat-sheet-delete', Ph.trash, c.fleet ? 'Clear the messages' : 'Delete', chatDeleteWhat(c)),
          const SizedBox(height: 6),
        ],
      ),
    );
  },
);

/// A new group: its name, icon and colour, and its members (nodes of the fleet).
class ChatNewGroup extends StatefulWidget {
  const ChatNewGroup({super.key});

  @override
  State<ChatNewGroup> createState() => _ChatNewGroupState();
}

class _ChatNewGroupState extends State<ChatNewGroup> {
  final _name = TextEditingController();
  int _icon = 0, _colour = 0;
  final _members = <String>{};
  bool _going = false;

  @override
  void dispose() {
    _name.dispose();
    super.dispose();
  }

  Future<void> _make() async {
    setState(() => _going = true);
    final c = await TalkChat.I.newGroup(_name.text, _icon, _colour, _members.toList());
    if (!mounted) return;
    setState(() => _going = false);
    if (c != null) Navigator.pop(context, c.id);
  }

  @override
  Widget build(BuildContext context) {
    final nodes = chatNodes();
    final preview = ChatConv('g000000', name: _name.text, icon: _icon, colour: _colour);
    return BarPage(
      title: 'New group',
      style: T.h2,
      body: ListenableBuilder(
        listenable: TalkChat.I,
        builder: (context, _) {
          final car = CarSplit.of(context);
          final head = [
            Center(child: ChatAvatar(preview, size: 76)),
            Padding(
              padding: EdgeInsets.fromLTRB(car ? 0 : 24, 12, car ? 0 : 24, 0),
              child: TextField(
                key: const ValueKey('chat-group-name'),
                controller: _name,
                textAlign: TextAlign.center,
                style: T.h2,
                maxLength: ChatInfo.nameMax,
                decoration: InputDecoration(hintText: car ? 'Its name' : "The group's name", counterText: ''),
                onChanged: (_) => setState(() {}),
              ),
            ),
          ];
          final rest = [
            ChatLook(icon: _icon, colour: _colour, onIcon: (i) => setState(() => _icon = i), onColour: (i) => setState(() => _colour = i)),
            SectionHead('Members', icon: Ph.usersThree, trailing: Text('${_members.length + 1} of ${ChatInfo.membersMax}', style: T.silk)),
            if (nodes.isEmpty)
              Padding(
                padding: const EdgeInsets.symmetric(horizontal: 18),
                child: Text('No other node of the fleet has been heard: they show here once the mesh hears them.', style: T.meta),
              )
            else
              Group(
                children: [
                  for (final n in nodes)
                    Tile(
                      key: ValueKey('chat-group-node-${n.id}'),
                      title: n.label,
                      subtitle: Text(n.online ? '${n.id}  heard now' : '${n.id}  not heard lately', style: T.meta.copyWith(color: n.online ? C.green : C.muted)),
                      trailing: Icon(_members.contains(n.id) ? PhF.checkSquare : Ph.square, color: _members.contains(n.id) ? C.accent : C.silkMark),
                      onTap: () => setState(() => _members.contains(n.id) ? _members.remove(n.id) : _members.add(n.id)),
                    ),
                ],
              ),
          ];
          final make = [
            if (TalkChat.I.note.isNotEmpty)
              Padding(padding: EdgeInsets.fromLTRB(car ? 0 : 18, 10, car ? 0 : 18, 0), child: Text(TalkChat.I.note, style: T.meta.copyWith(color: C.red))),
            Padding(
              padding: EdgeInsets.fromLTRB(car ? 0 : 16, 18, car ? 0 : 16, 0),
              child: Btn(
                'Make the group',
                key: const ValueKey('chat-group-make'),
                icon: Ph.usersThree,
                kind: BtnKind.filled,
                expand: true,
                onTap: _going || _members.isEmpty || _members.length + 1 > ChatInfo.membersMax ? null : () => unawaited(_make()),
              ),
            ),
          ];
          // a car's low, wide screen: its name in a column with what makes it, its looks and members beside
          if (car) {
            return CarSplit(
              side: [Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [...head, ...make])],
              child: ListView(padding: const EdgeInsets.only(bottom: 24), children: rest),
            );
          }
          return ListView(padding: const EdgeInsets.only(bottom: 32), children: [const SizedBox(height: 12), ...head, ...rest, ...make]);
        },
      ),
    );
  }
}
