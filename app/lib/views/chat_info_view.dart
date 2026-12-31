// Talk > Chat, a conversation's info: its ring and name (a group's for all its members; a node's
// here only), its photo (chat_photo_view.dart) or its icon and colour, its disappearing timer, a
// group's members (add, take out; whose key the board has), the key it is sealed with (a direct
// message's safety code, to compare in person; a node's changed key trusted), and leaving a group
// or forgetting a conversation here. A change to a group goes to its members as an info message,
// said in its thread.
import 'dart:async';

import 'package:flutter/material.dart';

import '../data/car_screen.dart' show CarScreen;
import '../data/talk.dart';
import '../data/talk_chat.dart';
import '../main.dart' show App, BarPage;
import '../theme.dart';
import 'chat_photo_view.dart';
import 'chat_style.dart';
import 'talk_view.dart' show talkerName;

/// The nodes of the fleet (online first, then by name) but this one: whom a message can be for.
List<({String id, String label, bool online})> chatNodes() {
  final self = TalkChat.I.self();
  final l = [
    for (final n in App.I.m.nodes.values)
      if (n.id.isNotEmpty && n.id.toUpperCase() != self) (id: n.id.toUpperCase(), label: n.label, online: n.online),
  ]..sort((a, b) => a.online != b.online ? (a.online ? -1 : 1) : a.label.compareTo(b.label));
  return l;
}

/// Nodes picked (several when [many]), from the fleet but [except]: their ids, null when let be.
Future<List<String>?> pickNodes(BuildContext context, {required String title, bool many = false, Set<String> except = const {}}) =>
    showDialog<List<String>>(
      context: context,
      builder: (d) {
        final picked = <String>{};
        final nodes = [
          for (final n in chatNodes())
            if (!except.contains(n.id)) n,
        ];
        return StatefulBuilder(
          builder: (context, set) => AlertDialog(
            backgroundColor: C.panel,
            shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(3), side: const BorderSide(color: C.silkLine)),
            title: Text(title, style: T.h2),
            content: SizedBox(
              width: 360,
              child: nodes.isEmpty
                  ? Text('No other node of the fleet has been heard: they show here once the mesh hears them.', style: T.body)
                  : ListView(
                      shrinkWrap: true,
                      children: [
                        for (final n in nodes)
                          InkWell(
                            key: ValueKey('chat-node-${n.id}'),
                            onTap: () {
                              if (!many) return Navigator.pop(d, [n.id]);
                              set(() => picked.contains(n.id) ? picked.remove(n.id) : picked.add(n.id));
                            },
                            child: Padding(
                              padding: const EdgeInsets.symmetric(vertical: 9),
                              child: Row(
                                children: [
                                  ChatAvatar(ChatConv(n.id), size: 34),
                                  const SizedBox(width: 12),
                                  Expanded(
                                    child: Column(
                                      crossAxisAlignment: CrossAxisAlignment.start,
                                      children: [
                                        Text(n.label, style: T.row),
                                        Text(n.online ? '${n.id}  heard now' : '${n.id}  not heard lately', style: T.meta.copyWith(color: n.online ? C.green : C.muted)),
                                      ],
                                    ),
                                  ),
                                  if (many) Icon(picked.contains(n.id) ? PhF.checkSquare : Ph.square, color: picked.contains(n.id) ? C.accent : C.silkMark),
                                ],
                              ),
                            ),
                          ),
                      ],
                    ),
            ),
            actions: [
              TextButton(onPressed: () => Navigator.pop(d), child: const Text('Close')),
              if (many) TextButton(key: const ValueKey('chat-nodes-done'), onPressed: picked.isEmpty ? null : () => Navigator.pop(d, picked.toList()), child: const Text('Add')),
            ],
          ),
        );
      },
    );

/// The icon and colour pickers of a conversation (a group's, a node's here): drawn icons on the
/// theme's colours.
class ChatLook extends StatelessWidget {
  const ChatLook({super.key, required this.icon, required this.colour, required this.onIcon, required this.onColour});
  final int icon, colour;
  final ValueChanged<int> onIcon, onColour;

  @override
  Widget build(BuildContext context) {
    final col = chatColours[colour % chatColours.length];
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        const SectionHead('Colour', icon: Ph.palette),
        Padding(
          padding: const EdgeInsets.symmetric(horizontal: 18),
          child: Wrap(
            spacing: 10,
            runSpacing: 10,
            children: [
              for (var i = 0; i < chatColours.length; i++)
                InkWell(
                  key: ValueKey('chat-colour-$i'),
                  onTap: () => onColour(i),
                  customBorder: const CircleBorder(),
                  child: Container(
                    width: CarScreen.I.on ? carKeyH : 30,
                    height: CarScreen.I.on ? carKeyH : 30,
                    decoration: BoxDecoration(
                      shape: BoxShape.circle,
                      color: chatColours[i],
                      border: Border.all(color: i == colour ? C.text : Colors.transparent, width: 2),
                    ),
                  ),
                ),
            ],
          ),
        ),
        const SectionHead('Icon', icon: Ph.shapes),
        Padding(
          padding: const EdgeInsets.symmetric(horizontal: 14),
          child: Wrap(
            spacing: 6,
            runSpacing: 6,
            children: [
              for (var i = 0; i < chatIcons.length; i++)
                InkWell(
                  key: ValueKey('chat-icon-$i'),
                  onTap: () => onIcon(i),
                  customBorder: const CircleBorder(),
                  child: Container(
                    width: 44,
                    height: 44,
                    decoration: BoxDecoration(
                      shape: BoxShape.circle,
                      color: i == icon ? col.withValues(alpha: 0.14) : null,
                      border: Border.all(color: i == icon ? col : C.silkLine, width: i == icon ? 1.6 : 1),
                    ),
                    child: Icon(chatIcons[i], size: 21, color: i == icon ? col : C.silk),
                  ),
                ),
            ],
          ),
        ),
      ],
    );
  }
}

/// The disappearing timer's choices, and what it does and does not do.
class ChatTimerPick extends StatelessWidget {
  const ChatTimerPick({super.key, required this.code, required this.onPick});
  final int code;
  final ValueChanged<int> onPick;

  @override
  Widget build(BuildContext context) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      const SectionHead('Disappearing messages', icon: Ph.timer),
      Padding(
        padding: const EdgeInsets.symmetric(horizontal: 16),
        child: Wrap(
          spacing: 8,
          runSpacing: 8,
          children: [
            for (var i = 0; i < chatTimers.length; i++)
              Chip2(chatTimerNames[i], key: ValueKey('chat-timer-$i'), on: i == code, color: i == 0 ? C.accent : C.violet, onTap: () => onPick(i)),
          ],
        ),
      ),
      Padding(
        padding: const EdgeInsets.fromLTRB(18, 10, 18, 0),
        child: Text(
          "New messages are deleted that long after they were sent (yours) or first read (others'), on the members' devices and boards. It cannot stop a screenshot, or a device someone changed.",
          style: T.meta.copyWith(height: 1.45),
        ),
      ),
    ],
  );
}

/// Whose key the board has, for a group's member line.
String _memberKey(TalkChat ch, String m) {
  final k = ch.keys[m];
  if (k == null) return 'no key yet';
  return k.changed ? 'key changed' : 'key here';
}

/// What a conversation is sealed with, said plainly: the fleet key (and who can read it), its own
/// key (a direct message's safety code to compare), its key not here yet, a node's changed key to
/// trust; and what no key hides.
class ChatKeySection extends StatelessWidget {
  const ChatKeySection(this.c, {super.key});
  final ChatConv c;

  @override
  Widget build(BuildContext context) {
    final ch = TalkChat.I, name = chatName(c);
    final seal = ch.sealOf(c, fleetOpen: Talk.I.cipherShown == 'none');
    final k = c.dm ? ch.keys[c.id] : null, pq = k?.pq;
    final tiles = <Widget>[
      switch (seal) {
        ChatSeal.open => _tile(Ph.lockSimpleOpen, C.red, 'Not encrypted', 'The mesh has no fleet key: anyone in radio range can read this.'),
        ChatSeal.fleet when c.fleet => _tile(
          PhF.lockSimple,
          C.green,
          'Sealed under the fleet key',
          'AES-256-GCM, as every frame on the mesh: every board in the fleet can read it, and no board without the key can.',
        ),
        ChatSeal.fleet => _tile(
          PhF.lockSimple,
          C.green,
          'Sealed under the fleet key',
          ch.keysOn == false
              ? "Your board's firmware has no keys of a conversation's own: every board in the fleet could read this. Update it under Fleet > Firmware."
              : 'Every board in the fleet could read this until your board says it has keys of a conversation\'s own (connect it).',
        ),
        ChatSeal.own when c.dm && ch.oldFw.containsKey(c.id) => _tile(
          Ph.warning,
          C.amber,
          'Firmware from before',
          "$name's board sent yours something under X25519 alone: its firmware is from before post-quantum keys, so it was not taken, and nothing goes to it. Update it under Fleet > Firmware and your two boards make one (ML-KEM-768).",
        ),
        ChatSeal.own when pq == 'up' => _tile(
          PhF.lockKey,
          C.green,
          'Private, post-quantum',
          "Sealed under a key your two boards made with ML-KEM-768 on top of their X25519 key: no other board can open it, the fleet's included, and a recording of it stays sealed even against a quantum computer later. The key lives only in the boards' memory and is made new every few hours.",
        ),
        ChatSeal.own when pq == 'silent' => _tile(
          Ph.cellSignalSlash,
          C.amber,
          'Post-quantum, no answer',
          "Nothing between your two boards goes under less than a key they make with ML-KEM-768 on top of their X25519 key. $name's board did not answer the last exchange for one: ${k!.mlkem ? 'it is out of range' : 'it is out of range, or its firmware is from before post-quantum keys (update it under Fleet > Firmware)'}. What you send asks it again, and is marked not sent if no key comes.",
        ),
        ChatSeal.own when pq == 'making' || pq == 'none' => _tile(
          PhF.lockKey,
          C.green,
          'Private, post-quantum',
          "Sealed under a key your two boards make with ML-KEM-768 on top of their X25519 key: no other board can open it, the fleet's included, and nothing ever goes under less. ${pq == 'making' ? 'They are making it now' : 'They make it as soon as they hear each other'}: what you send before it is ready waits a moment on your board.",
        ),
        ChatSeal.own when c.group && ch.gpq.contains(c.id) => _tile(
          PhF.lockKey,
          C.green,
          'Private, post-quantum',
          "Sealed under the group's own key (key ${ch.gkeys[c.id]}), which only its members' boards have. A new key is made whenever its members change: someone taken out cannot read what follows, someone put in cannot read what came before. It reaches each member's board only under a post-quantum key of your two boards (ML-KEM-768): a member on firmware from before those does not get it until it is updated.",
        ),
        ChatSeal.own => _tile(
          PhF.lockKey,
          C.green,
          'Private',
          c.group
              ? "Sealed under the group's own key (key ${ch.gkeys[c.id]}), which only its members' boards have. A new key is made whenever its members change: someone taken out cannot read what follows, someone put in cannot read what came before. It reaches each member's board sealed under the key of your two boards."
              : 'Sealed under a key of your two boards: no other board can open it, the fleet\'s included.',
        ),
        ChatSeal.waiting => _tile(
          Ph.hourglassMedium,
          C.amber,
          'No key yet',
          c.group
              ? "The group's key is made with the first message sent in it, and handed to its members' boards. A board on firmware from before private conversations cannot have it."
              : "$name's board has not sent its key to yours yet: it has been asked for. What you send waits and goes once it comes. A board on firmware from before private conversations never sends one.",
        ),
        ChatSeal.changed => _tile(
          Ph.warning,
          C.red,
          'Key changed',
          "$name's board says it has a new key. A board that was reset makes one; so would a board pretending to be $name's. Messages still go under the key you had, which a reset board cannot read. Compare the safety code with $name, then trust the new key.",
        ),
      },
    ];
    final code = c.dm && (seal == ChatSeal.own || seal == ChatSeal.changed) ? ch.safetyCode(c.id) : null;
    if (code != null) {
      final g = code.split(' ');
      tiles.add(
        Padding(
          key: const ValueKey('chat-safety'),
          padding: const EdgeInsets.fromLTRB(16, 12, 16, 12),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(seal == ChatSeal.changed ? 'SAFETY CODE WITH THE NEW KEY' : 'SAFETY CODE', style: T.label),
              const SizedBox(height: 8),
              for (final row in [g.sublist(0, 4), g.sublist(4)])
                Padding(
                  padding: const EdgeInsets.only(bottom: 4),
                  child: Text(
                    row.join('  '),
                    style: const TextStyle(fontFamily: mono, fontSize: 18, fontWeight: FontWeight.w600, color: C.text, letterSpacing: 1.2),
                  ),
                ),
              const SizedBox(height: 6),
              Text(
                "Compare it with $name's, side by side or over a call you trust: the same numbers on both mean no other board stands between your two.",
                style: T.meta.copyWith(height: 1.4),
              ),
            ],
          ),
        ),
      );
    }
    if (seal == ChatSeal.changed) {
      tiles.add(
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 0, 16, 12),
          child: Btn('Trust the new key', key: const ValueKey('chat-trust'), icon: Ph.sealCheck, color: C.accent, expand: true, onTap: () => unawaited(ch.trust(c.id))),
        ),
      );
    }
    if (seal == ChatSeal.waiting && c.dm) {
      tiles.add(
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 0, 16, 12),
          child: Btn('Ask for it again', key: const ValueKey('chat-ask'), icon: Ph.arrowClockwise, kind: BtnKind.ghost, expand: true, onTap: () => unawaited(ch.askKey(c.id, again: true))),
        ),
      );
    }
    if (!c.fleet && ch.keysOn == true) {
      tiles.add(
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 4, 16, 12),
          child: Text(
            [
              'The keys are made on the boards and stay there: this app never has them.',
              'Boards of the fleet still see who writes to whom, when and how much.',
              'It cannot stop a screenshot, or a board someone has in hand.',
              if (!ch.myKept) 'Your board could not keep its key (its storage is full): it makes a new one at every start, and the others see it change.',
            ].join(' '),
            key: const ValueKey('chat-key-limits'),
            style: T.meta.copyWith(height: 1.45, color: ch.myKept ? C.muted : C.amber),
          ),
        ),
      );
    }
    return Group(children: tiles);
  }

  Widget _tile(IconData icon, Color color, String title, String text) =>
      Tile(icon: icon, color: color, title: title, subtitle: Text(text, style: T.meta.copyWith(height: 1.4)));
}

class ChatInfoView extends StatefulWidget {
  const ChatInfoView(this.id, {super.key});
  final String id;

  @override
  State<ChatInfoView> createState() => _ChatInfoViewState();
}

class _ChatInfoViewState extends State<ChatInfoView> {
  late final TextEditingController _name = TextEditingController(text: TalkChat.I.peek(widget.id).name);

  @override
  void dispose() {
    _name.dispose();
    super.dispose();
  }

  Future<void> _rename() async {
    final c = TalkChat.I.peek(widget.id);
    if (_name.text.trim() != c.name) await TalkChat.I.update(c, name: _name.text);
  }

  @override
  Widget build(BuildContext context) => BarPage(
    title: widget.id == chatFleet ? 'Fleet' : 'Conversation',
    style: T.h2,
    body: ListenableBuilder(
      listenable: TalkChat.I,
      builder: (context, _) {
        final ch = TalkChat.I, c = ch.peek(widget.id), me = ch.self();
        final named = c.group || c.dm;
        final car = CarSplit.of(context);
        final head = [
          Center(child: ChatAvatar(c, size: 76)),
          const SizedBox(height: 12),
          if (named && !c.left)
            Padding(
              padding: EdgeInsets.symmetric(horizontal: car ? 0 : 24),
              child: TextField(
                key: const ValueKey('chat-name'),
                controller: _name,
                textAlign: TextAlign.center,
                style: T.h2,
                maxLength: ChatInfo.nameMax,
                decoration: InputDecoration(hintText: c.group ? (car ? 'Its name' : 'The group\'s name') : talkerName(c.id), counterText: ''),
                onSubmitted: (_) => unawaited(_rename()),
                onTapOutside: (_) => unawaited(_rename()),
              ),
            )
          else
            Center(child: Text(chatName(c), style: T.h2)),
          const SizedBox(height: 6),
          Center(child: Text(chatWhat(c), style: T.meta)),
          if (c.dm)
            Padding(
              padding: const EdgeInsets.only(top: 6),
              child: Center(child: Text('A name here is yours alone: the node keeps its own.', textAlign: car ? TextAlign.center : null, style: T.meta.copyWith(color: C.faint))),
            ),
          if (ch.note.isNotEmpty) Padding(padding: EdgeInsets.fromLTRB(car ? 0 : 24, 10, car ? 0 : 24, 0), child: Text(ch.note, style: T.meta.copyWith(color: C.red))),
        ];
        final rest = [
          if (named && !c.left) ChatPhotoPick(c),
          if (named && !c.left)
            ChatLook(
              icon: c.icon,
              colour: c.colour,
              onIcon: (i) => unawaited(ch.update(c, icon: i)),
              onColour: (i) => unawaited(ch.update(c, colour: i)),
            ),
          if (!c.left) ChatTimerPick(code: c.timer, onPick: (i) => unawaited(ch.update(c, timer: i))),
          if (c.group) ...[
            SectionHead('Members', icon: Ph.usersThree, trailing: Text('${c.members.length} of ${ChatInfo.membersMax}', style: T.silk)),
            Group(
              children: [
                for (final m in c.members)
                  Tile(
                    key: ValueKey('chat-member-$m'),
                    title: m == me ? 'You' : talkerName(m),
                    subtitle: Text(m == me || ch.keysOn != true ? m : '$m  ${_memberKey(ch, m)}', style: T.meta),
                    trailing: m == me || c.left
                        ? null
                        : IconButton(
                            key: ValueKey('chat-member-out-$m'),
                            tooltip: 'Take out of the group',
                            icon: const Icon(Ph.minusCircle, color: C.red),
                            onPressed: () => unawaited(ch.update(c, members: [for (final x in c.members) if (x != m) x])),
                          ),
                  ),
                if (!c.left && c.members.length < ChatInfo.membersMax)
                  Tile(
                    key: const ValueKey('chat-member-add'),
                    icon: Ph.userPlus,
                    color: C.accent,
                    title: 'Add members',
                    titleColor: C.accent,
                    onTap: () async {
                      final more = await pickNodes(context, title: 'Add to the group', many: true, except: c.members.toSet());
                      if (more != null && more.isNotEmpty) await ch.update(c, members: [...c.members, ...more]);
                    },
                  ),
              ],
            ),
          ],
          const SectionHead('Key', icon: Ph.lockKey),
          ChatKeySection(c),
          const SizedBox(height: 18),
          if (c.group && !c.left)
            Padding(
              padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 4),
              child: Btn('Leave the group', key: const ValueKey('chat-leave'), icon: Ph.signOut, color: C.red, kind: BtnKind.ghost, expand: true, onTap: () => unawaited(ch.leave(c))),
            ),
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 4),
            child: Btn(
              c.fleet ? 'Clear the fleet\'s messages here' : 'Delete this conversation here',
              key: const ValueKey('chat-forget'),
              icon: Ph.trash,
              color: C.red,
              kind: BtnKind.ghost,
              expand: true,
              onTap: () async {
                await ch.forget(c);
                if (!c.fleet && context.mounted) Navigator.of(context).popUntil((r) => r.isFirst);
              },
            ),
          ),
          Padding(
            padding: const EdgeInsets.fromLTRB(18, 4, 18, 0),
            child: Text(chatDeleteWhat(c), style: T.meta.copyWith(color: C.faint, height: 1.4)),
          ),
        ];
        // a car's low, wide screen: whose it is in a column, what it is set to beside it
        if (car) return CarSplit(side: [Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: head)], child: ListView(padding: const EdgeInsets.only(bottom: 24), children: rest));
        return ListView(padding: const EdgeInsets.only(bottom: 32), children: [const SizedBox(height: 12), ...head, ...rest]);
      },
    ),
  );
}
