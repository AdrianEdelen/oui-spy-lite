// Talk > Chat's own pieces, drawn as the rest of the app is (theme.dart): a conversation's picture
// (its icon, or a node's letter, dark on a solid disc of its colour: a conversation, never a
// node's status ring), the key a conversation is sealed with, its disappearing timer, and the
// names the screens use.
import 'package:flutter/material.dart';

import '../data/chat_photo.dart' show chatPhotoIcon;
import '../data/talk.dart';
import '../data/talk_chat.dart';
import '../theme.dart';
import 'talk_view.dart' show talkerName;

/// The icons a conversation can wear (its info's icon number is the index): drawn, never emoji.
const chatIcons = <IconData>[
  Ph.usersThree,
  Ph.broadcast,
  Ph.shieldCheck,
  Ph.crosshair,
  Ph.binoculars,
  Ph.radio,
  Ph.car,
  Ph.house,
  Ph.tent,
  Ph.mountains,
  Ph.tree,
  Ph.campfire,
  Ph.compass,
  Ph.mapPin,
  Ph.flag,
  Ph.target,
  Ph.lightning,
  Ph.star,
  Ph.heart,
  Ph.skull,
  Ph.eye,
  Ph.ghost,
  Ph.wrench,
  Ph.firstAid,
  Ph.bell,
  Ph.rocket,
  Ph.airplaneTilt,
  Ph.boat,
  Ph.anchor,
  Ph.planet,
  Ph.cat,
  Ph.dog,
];

/// The same icons filled, as a conversation's picture wears them ([ChatAvatar]): the index is
/// the same as [chatIcons]'.
const chatIconsFill = <IconData>[
  PhF.usersThree,
  PhF.broadcast,
  PhF.shieldCheck,
  PhF.crosshair,
  PhF.binoculars,
  PhF.radio,
  PhF.car,
  PhF.house,
  PhF.tent,
  PhF.mountains,
  PhF.tree,
  PhF.campfire,
  PhF.compass,
  PhF.mapPin,
  PhF.flag,
  PhF.target,
  PhF.lightning,
  PhF.star,
  PhF.heart,
  PhF.skull,
  PhF.eye,
  PhF.ghost,
  PhF.wrench,
  PhF.firstAid,
  PhF.bell,
  PhF.rocket,
  PhF.airplaneTilt,
  PhF.boat,
  PhF.anchor,
  PhF.planet,
  PhF.cat,
  PhF.dog,
];

/// Its colours (its info's colour number): the theme's own, bright and flat.
const chatColours = <Color>[C.teal, C.cyan, C.sky, C.green, C.lime, C.amber, C.orange, C.red, C.hot, C.pink, C.violet, C.purple];

/// A conversation's name: the fleet's room, a group's own, a node's (as named here, else its).
String chatName(ChatConv c) {
  if (c.fleet) return 'Fleet';
  if (c.group) return c.name.isEmpty ? 'Group' : c.name;
  return c.name.isNotEmpty ? c.name : talkerName(c.id);
}

/// What a conversation is, under its name on its info page (a node's id there).
String chatWhat(ChatConv c) {
  if (c.fleet) return 'Everyone on the mesh';
  if (c.group) {
    if (c.left) return 'You are no longer in this group';
    final n = c.members.length;
    return '$n ${n == 1 ? 'member' : 'members'}';
  }
  return c.name.isNotEmpty ? '${talkerName(c.id)}  ${c.id}' : c.id;
}

/// What a conversation is, under its name where it is talked in (its thread, its sheet in the
/// list): a direct message's node by name (when it was named here), never its id.
String chatSub(ChatConv c) {
  if (!c.dm) return chatWhat(c);
  final own = talkerName(c.id);
  return c.name.isNotEmpty && own != c.id && own != c.name ? own : 'Direct message';
}

Color chatColour(ChatConv c) {
  if (c.fleet) return C.teal;
  if (c.group || c.icon > 0 || c.colour > 0) return chatColours[c.colour % chatColours.length];
  return C.hue((int.tryParse(c.id, radix: 16) ?? 0) % 360);
}

/// What deleting conversation [c] here does ([TalkChat.forget]), said where it is offered: its
/// sheet in the list, its info page.
String chatDeleteWhat(ChatConv c) {
  if (c.fleet) return "Every message in the fleet's room goes from this app. The room stays.";
  final n = TalkChat.I.waiting.where((m) => m.conv == c.id).length;
  final held = switch (n) {
    0 => '',
    1 => ' The message waiting for its key never goes.',
    _ => ' The $n messages waiting for its key never go.',
  };
  final gone = 'Its messages and pictures go from this app.$held';
  if (c.group && !c.left) return '$gone You stay in the group: it shows again when someone writes in it.';
  if (c.group) return gone;
  return '$gone A new message from ${chatName(c)} brings it back.';
}

/// A line of the conversation's own (a note), its nodes by name ('@49709C' to the node's).
String chatNoteText(String s) => s.replaceAllMapped(RegExp(r'@([0-9A-F]{6})'), (m) => talkerName(m[1]!));

/// A conversation's picture: its photo in the circle when it has one ([TalkChat.photoOf]), else
/// its icon filled, dark on a solid disc of its colour (the fleet's room the broadcast; a node with
/// no icon chosen its name's first letter). Flat: no ring, no glow.
class ChatAvatar extends StatelessWidget {
  const ChatAvatar(this.c, {super.key, this.size = 52});
  final ChatConv c;
  final double size;

  @override
  Widget build(BuildContext context) {
    final photo = TalkChat.I.photoOf(c);
    if (photo == null) return _disc();
    return ClipOval(
      child: Image.memory(
        photo,
        key: ValueKey('chat-photo-${c.id}'),
        width: size,
        height: size,
        fit: BoxFit.cover,
        gaplessPlayback: true,
        filterQuality: FilterQuality.medium,
        errorBuilder: (_, _, _) => _disc(),
      ),
    );
  }

  Widget _disc() {
    final letter = c.dm && c.icon == 0 && c.colour == 0;
    final name = chatName(c);
    return Container(
      width: size,
      height: size,
      alignment: Alignment.center,
      decoration: BoxDecoration(shape: BoxShape.circle, color: chatColour(c)),
      child: letter
          ? Text(
              name.isEmpty ? '?' : String.fromCharCode(name.runes.first).toUpperCase(),
              style: TextStyle(fontFamily: sans, fontSize: size * 0.44, fontWeight: FontWeight.w700, color: C.bg, height: 1),
            )
          // (a group whose photo is not here yet: the icon it had before)
          : Icon(c.fleet ? PhF.broadcast : chatIconsFill[(c.icon == chatPhotoIcon ? c.iconWas : c.icon) % chatIconsFill.length], size: size * 0.5, color: C.bg),
    );
  }
}

/// What conversation [c] is sealed with ([TalkChat.sealOf]): its own key (Post-quantum where the
/// board makes its keys with ML-KEM-768 and nothing goes under less; Private on firmware from
/// before), the fleet key alone (the fleet's room; any conversation on a board with no keys of its
/// own), its own key not here yet, a node's key that changed, or nothing (the mesh has no key); a
/// direct message whose other board is on firmware from before post-quantum keys, or did not
/// answer for one, says so. Flat, as the app's other tags.
class ChatKeyTag extends StatelessWidget {
  const ChatKeyTag(this.c, {super.key});
  final ChatConv c;

  @override
  Widget build(BuildContext context) {
    final ch = TalkChat.I, k = c.dm ? ch.keys[c.id] : null;
    final pq = c.dm ? k?.pq != null : ch.gpq.contains(c.id);
    final (label, color, icon) = switch (ch.sealOf(c, fleetOpen: Talk.I.cipherShown == 'none')) {
      ChatSeal.open => ('Not encrypted', C.red, Ph.lockSimpleOpen),
      ChatSeal.fleet => ('Fleet key', C.green, PhF.lockSimple),
      ChatSeal.own when c.dm && ch.oldFw.containsKey(c.id) => ('Old firmware', C.amber, Ph.warning),
      ChatSeal.own when k?.silent == true => ('No answer', C.amber, Ph.cellSignalSlash),
      ChatSeal.own => (pq ? 'Post-quantum' : 'Private', C.green, PhF.lockKey),
      ChatSeal.waiting => ('No key yet', C.amber, Ph.hourglassMedium),
      ChatSeal.changed => ('Key changed', C.red, Ph.warning),
    };
    return Tag(label, key: const ValueKey('chat-key'), color: color, icon: icon);
  }
}

/// Why your message [m] in [c] never went ([ChatMsg.failed]), as it reads.
String chatNotSent(ChatMsg m, ChatConv c) => switch (m.failed) {
  'noanswer' =>
    "Not sent: ${chatName(c)}'s board did not answer for a post-quantum key. It is out of range, or its firmware is from before post-quantum keys (update it under Fleet > Firmware). Nothing of it went out.",
  _ => "Not sent: no post-quantum key could be made with ${chatName(c)}'s board in time (out of range?). Nothing of it went out.",
};

/// What a thread says of its post-quantum keys when something stands in the way, else null: a
/// direct message's other board on firmware from before them (it sent something not taken) or not
/// answering for one, a group's members on firmware from before.
String? chatPqNote(ChatConv c) {
  final ch = TalkChat.I;
  if (c.dm) {
    final name = chatName(c), k = ch.keys[c.id];
    if (ch.oldFw.containsKey(c.id)) {
      return "$name's board has firmware from before post-quantum keys: nothing goes between your two boards until it is updated (Fleet > Firmware).";
    }
    if (k != null && k.silent && !k.mlkem) {
      return "$name's board has not answered for a post-quantum key: it is out of range, or its firmware is from before post-quantum keys (update it under Fleet > Firmware). What you send asks it again.";
    }
    return null;
  }
  if (!c.group) return null;
  final old = [
    for (final id in c.members)
      if (ch.oldFw.containsKey(id)) talkerName(id),
  ];
  if (old.isEmpty) return null;
  return "${old.join(', ')} ${old.length == 1 ? "has" : "have"} firmware from before post-quantum keys: the group's key does not go to ${old.length == 1 ? 'that board' : 'those boards'} until ${old.length == 1 ? 'it is' : 'they are'} updated (Fleet > Firmware).";
}

/// A conversation's disappearing timer, when it has one.
class ChatTimerTag extends StatelessWidget {
  const ChatTimerTag(this.code, {super.key});
  final int code;

  @override
  Widget build(BuildContext context) => code <= 0 ? const SizedBox.shrink() : Tag(chatTimerShort[code], color: C.violet, icon: Ph.timer);
}

/// An unread count: a flat accent pill, its number in the ground's dark.
class ChatUnread extends StatelessWidget {
  const ChatUnread(this.n, {super.key});
  final int n;

  @override
  Widget build(BuildContext context) => Container(
    constraints: const BoxConstraints(minWidth: 20),
    padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 2),
    decoration: BoxDecoration(color: C.accent, borderRadius: BorderRadius.circular(10)),
    child: Text(
      n > 99 ? '99+' : '$n',
      textAlign: TextAlign.center,
      style: const TextStyle(fontFamily: mono, fontSize: 11, fontWeight: FontWeight.w700, color: C.bg, height: 1.2),
    ),
  );
}
