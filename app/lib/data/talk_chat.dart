// CHAT, conversations of text and pictures over the OUI-SPY Mesh (the firmware's chat.cpp),
// Talk's second tab. A conversation is the fleet's room (every board on the mesh), one node (a
// direct message) or a group (the nodes in it). Every frame is sealed under the fleet key; the
// fleet's room has that alone, so any board of the fleet can read it. A direct message and a
// group are sealed again under keys of their own, which the boards make and keep (this app never
// has them): a DM's from the two boards' X25519 keys, a group's handed to its members' boards.
// The board says what it has:
//   CHATKEY {"id":"AD5484","fp":"<16 hex>","state":"me|me-unsaved|new|ok|changed","next":"<16 hex>","pq":"up","mlkem":1}
//   CHATGKEY {"g":"6A11F0","epoch":3,"from":"AD5484","pq":1}   (epoch 0: none)   OK chat keys <boards> <groups>
// A board's key is kept as first heard; a different one later is said (state changed, its "next")
// and the key first heard stays in use until the new one is trusted here, with the fingerprint its
// safety code showed (`chat trust <id> <next>`): a forged key cuts nothing off, and the key trusted
// is the one compared. A message for a conversation whose key is
// not here yet waits in its thread (the board is asked for it: `chat ask <id>`, a group's made
// with its info) and goes once it comes; a board with no keys (firmware from before them) seals
// everything under the fleet key alone, and the badge says so.
// A direct message's key is made post-quantum by the two boards themselves (ML-KEM-768 on top of
// their X25519 key, the firmware's chat_pq.h; the keys stay in the boards' memory), ahead of time
// once they hear each other, and nothing ever goes under X25519 alone: "pq" says where the DMs with
// that board are: up (that key), making (being made: what is sent waits on the board a moment),
// silent (it did not answer the last exchange: away, or firmware from before ML-KEM), none (none
// yet); no "pq": this board's firmware has none of it (its DMs under X25519). "mlkem" (1): that
// board has answered one. A group's key goes to its members only under those keys ("pq" 1 on its
// CHATGKEY). What the board gives up on, and a board on firmware from before that sent something
// not taken, it says on its own (never an answer to a command):
//   CHATNOTE {"id":"AD5484","why":"late|noanswer|old","mid":<mid>}   ("pic": a picture; "old": neither)
// late: its key was not made in time (that board away); noanswer: that board did not answer for one
// (away, or firmware from before). A message given up is said so again on its own line in `chat
// list` ("failed"), for an app that was away then.
// The board does the radio; the app sends with
//   chat <all|NODEID|gGROUP> <base64 of the UTF-8 text> [timer] [!]   (!: a DM's or group's, on a board with keys)
// and reads every message the board sends or hears as a CHAT line; `chat list` gives the board's
// last few again (and the groups' info), `chat groups` the groups the board is in; "sealed" says a
// message was sealed under its conversation's own key:
//   CHAT {"from":"49709C","to":"*","g":"6A11F0","mid":1234,"text":"...","mine":0,"old":0,"rssi":-60,"tm":3,"sealed":1}
//   OK chat <mid>   OK chat list <n>   OK chat groups g6A11F0 ...   ERR chat: <why>
// "to" is the node a direct message is for, else "*"; "g" a group's id; "tm" its disappearing
// timer's code. A message the board sent comes back as its own line (mine), so what shows is what
// went out. Each board that has a message says so (CHATACK {"mid","by"}), shown as who has it.
//
// A conversation's info (a group's name, icon, colour, members, and any conversation's
// disappearing timer) goes to its members as an info message, `chat info <to> <base64>`, the
// bytes [ChatInfo] makes (the firmware's chat_core.h chat_info_t); each board shows it as
// CHATINFO {"from","to","g","mid","b","mine","old"}. A board listed in a group's members is in it;
// one an update leaves out is not any more.
//
// A picture (talk_pic.dart makes it a small JPEG) goes up to the board in pieces, each answered:
//   chat picbegin <to> <bytes> [timer]   OK chat picbegin <mid>
//   chat picdata <offset> <base64>       OK chat picdata <end>   (ERR chat: expected offset N)
//   chat picsend                         OK chat pic <mid> <n>, then its CHATPIC line (mine)
// One heard comes whole: its bytes as CHATPICD {"from","mid","o","b"} lines, then its CHATPIC
// line; one whose pieces ran out comes as CHATPIC with "lost". `chat picget <FROM> <mid>` gives a
// kept one again.
//
// A conversation's photo (chat_photo.dart: any picture, cropped to its circle, a small JPEG) shows
// in place of its icon. A direct message's is this device's alone, as the name and icon given it
// here are. A group's goes to its members: its info with [chatPhotoIcon] for its icon (the group
// shows its photo), then the photo as a picture in the group with no timer, marked in the JPEG as
// the group's photo for that info's version; each app takes it as the group's picture, never as a
// message (an app from before photos shows it as one, and an icon). An info after it with another
// icon takes the photo away; a member put in later gets it again with the info that put them in.
//
// Disappearing messages: a conversation's timer (off, 30 s, 5 min, 1 h, 1 day, 1 week) goes with
// each message sent in it. A message of yours goes that long after it was sent, one from another
// node that long after it was first on view here: from this device (the list and its pictures)
// and from what the boards keep. It cannot stop a screenshot, or a device someone changed.
//
// A board whose firmware has no CHAT says nothing to `chat list`: after [silentS] the tab says so.
// Everything is kept here (talk/chat.json, the newest [keep] messages; the pictures in talk/pics;
// talk/ is the app's documents', on Linux its own data folder's: talk_dir.dart). A message heard while its thread is not on view counts in its
// conversation's unread (the conversation list's, the CHAT tab's and the Talk tab's badges) and
// goes to [onNew] (a notification while the app is not in front: alerts.dart).
//
// A conversation deleted here ([forget]) goes with its messages, its pictures and what waited for
// its key. The board keeps its last few (CHAT_KEEP) and `chat list` says them again: what was
// deleted is remembered by its sender and mid ([goneKeep] of them, kept with the rest), so they
// do not come back. A new message brings the conversation back with that one alone. A group this
// board is still in keeps its name and members, out of the list ([ChatConv.hidden]) until someone
// writes in it; the fleet's room is emptied, never gone.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter/foundation.dart';

import 'blue_modes.dart' show Board;
import 'chat_photo.dart';
import 'steady.dart';
import 'talk_codec.dart' show talkAudioRate, talkWav;
import 'talk_dir.dart';
import 'talk_pic.dart' show chatPicMax;
import 'whole_file.dart';

/// A disappearing timer's codes (chat_core.h CHAT_TIMER_*): seconds, 0 off.
const chatTimers = [0, 30, 300, 3600, 86400, 604800];
const chatTimerNames = ['Off', '30 seconds', '5 minutes', '1 hour', '1 day', '1 week'];
const chatTimerShort = ['', '30S', '5M', '1H', '1D', '1W'];

/// The fleet's room's id.
const chatFleet = '*';

/// A conversation's info, as the boards carry it (chat_core.h chat_info_t): its version (a later
/// one wins), icon and colour (the app's own sets), timer, members (a group's), name.
class ChatInfo {
  ChatInfo({this.ver = 0, this.icon = 0, this.colour = 0, this.timer = 0, List<String>? members, this.name = ''}) : members = members ?? [];
  int ver, icon, colour, timer;
  List<String> members;
  String name;

  static const membersMax = 16, nameMax = 48;

  Uint8List encode() {
    final b = BytesBuilder()
      ..addByte(ver & 0xFF)
      ..addByte((ver >> 8) & 0xFF)
      ..addByte(icon & 0xFF)
      ..addByte(colour & 0xFF)
      ..addByte(timer & 0xFF)
      ..addByte(members.length);
    for (final m in members) {
      for (var i = 0; i < 3; i++) {
        b.addByte(int.parse(m.substring(2 * i, 2 * i + 2), radix: 16));
      }
    }
    b.add(utf8.encode(name));
    return b.toBytes();
  }

  static ChatInfo? decode(List<int> b) {
    if (b.length < 6) return null;
    final n = b[5];
    if (b[4] >= chatTimers.length || n > membersMax || b.length < 6 + 3 * n) return null;
    final members = [
      for (var i = 0; i < n; i++) [for (var k = 0; k < 3; k++) b[6 + 3 * i + k].toRadixString(16).padLeft(2, '0')].join().toUpperCase(),
    ];
    final nb = b.sublist(6 + 3 * n);
    if (nb.length > nameMax) return null;
    String name;
    try {
      name = utf8.decode(nb);
    } catch (_) {
      return null;
    }
    return ChatInfo(ver: b[0] | (b[1] << 8), icon: b[2], colour: b[3], timer: b[4], members: members, name: name);
  }
}

/// A photo's file, as this app names one (photos/ and the conversation's id).
final _photoName = RegExp(r'^photos/g?[0-9A-F]{6}-[0-9]+\.jpg$');

/// A conversation: the fleet's room ([chatFleet]), a node (its id: a direct message), or a group
/// ('g' and its id).
class ChatConv {
  ChatConv(this.id, {this.name = '', this.icon = 0, this.colour = 0, this.timer = 0, List<String>? members, this.ver = 0})
    : members = members ?? [];

  final String id;

  /// A group's name, as its members set it; a node's here only ('' its own name).
  String name;
  int icon, colour, timer, ver;
  List<String> members;

  /// Messages not yet on view.
  int unread = 0;

  /// A group this node is no longer in (left, or taken out of it).
  bool left = false;

  /// A group this node is still in, deleted here: out of the list, its name and members kept,
  /// until someone writes in it.
  bool hidden = false;

  /// Its photo's file in the chat's folder (photos/...), when it has one ([TalkChat.photoOf] says
  /// when it shows: a group's while its info's icon is [chatPhotoIcon]).
  String? photo;

  /// A group's photo's version: its info's when the photo came, so an older photo or info never
  /// undoes a newer one.
  int photoVer = 0;

  /// A group's icon before its photo: what taking the photo away goes back to.
  int iconWas = 0;

  bool get fleet => id == chatFleet;
  bool get group => id.startsWith('g');
  bool get dm => !fleet && !group;

  /// What the board's verbs take: all, a node's id, or g and a group's.
  String get to => fleet ? 'all' : id;

  Map<String, dynamic> toJson() => {
    'id': id,
    'name': name,
    'icon': icon,
    'colour': colour,
    'timer': timer,
    'ver': ver,
    if (members.isNotEmpty) 'members': members,
    if (unread > 0) 'unread': unread,
    if (left) 'left': true,
    if (hidden) 'hidden': true,
    if (photo != null) 'photo': photo,
    if (photoVer > 0) 'photoVer': photoVer,
    if (iconWas > 0) 'iconWas': iconWas,
  };

  static ChatConv? fromJson(Object? j) {
    if (j is! Map || j['id'] is! String) return null;
    return ChatConv(
        j['id'] as String,
        name: j['name'] is String ? j['name'] as String : '',
        icon: (j['icon'] as num?)?.toInt() ?? 0,
        colour: (j['colour'] as num?)?.toInt() ?? 0,
        timer: ((j['timer'] as num?)?.toInt() ?? 0).clamp(0, chatTimers.length - 1),
        ver: (j['ver'] as num?)?.toInt() ?? 0,
        members: [if (j['members'] is List) for (final m in j['members'] as List) '$m'],
      )
      ..unread = (j['unread'] as num?)?.toInt() ?? 0
      ..left = j['left'] == true
      ..hidden = j['hidden'] == true
      ..photo = j['photo'] is String && _photoName.hasMatch(j['photo'] as String) ? j['photo'] as String : null
      ..photoVer = (j['photoVer'] as num?)?.toInt() ?? 0
      ..iconWas = (j['iconWas'] as num?)?.toInt() ?? 0;
  }
}

class ChatMsg {
  ChatMsg({
    required this.from,
    required this.to,
    required this.mid,
    required this.text,
    required this.t,
    this.conv = chatFleet,
    this.mine = false,
    this.rssi = 0,
    this.pic,
    this.lost = false,
    this.note = false,
    this.timer = 0,
    this.readAt,
    this.sealed = false,
    this.waiting = false,
    this.voice = 0,
    this.clip,
    this.failed,
    Set<String>? acks,
  }) : acks = acks ?? <String>{};

  /// Who sent it: their node id.
  final String from;

  /// Who it is for: '*' everyone (or a group's members), else a node id.
  final String to;
  final int mid;
  final String text;

  /// When it came (wall clock, s).
  final double t;

  /// Its conversation ([ChatConv.id]).
  final String conv;
  final bool mine;
  final int rssi;

  /// A picture: its file in the chat's folder (pics/...), else null.
  final String? pic;

  /// A picture that did not come through: its pieces ran out before it was whole.
  final bool lost;

  /// A line of the conversation's own (a group named, someone added, the timer set): [text] says it.
  final bool note;

  /// Its disappearing timer's code (0 off).
  final int timer;

  /// When it was first on view here (wall clock, s): another node's message's timer runs from it.
  double? readAt;

  /// The nodes that have said they have it (a message of this node's).
  final Set<String> acks;

  /// Sealed under its conversation's own key (else under the fleet key alone).
  final bool sealed;

  /// A message of yours not sent yet: its conversation's key is not on the board yet ([TalkChat.waiting]).
  final bool waiting;

  /// A message of yours the board never sent (no post-quantum key for it), as the board says why:
  /// 'late' its key was not made in time, 'noanswer' its board did not answer for one; null when
  /// it went (or is going).
  String? failed;

  /// An over talked in the conversation (push to talk, sealed under its key): how long (s), 0 when
  /// it is not one; [clip] its sound in the chat's folder (voice/...), null when there is none to
  /// play (talked with the board's own microphone, or nothing of it came through).
  final double voice;
  final String? clip;

  bool get dm => to != '*';
  String get key => '$from/$mid';

  /// When it goes (wall clock, s); null while it stays (no timer, or not yet read).
  double? get expiresAt => timer <= 0 ? null : (mine ? t + chatTimers[timer] : (readAt == null ? null : readAt! + chatTimers[timer]));

  Map<String, dynamic> toJson() => {
    'from': from,
    'to': to,
    'mid': mid,
    'text': text,
    't': t,
    'conv': conv,
    'mine': mine,
    'rssi': rssi,
    if (pic != null) 'pic': pic,
    if (lost) 'lost': true,
    if (note) 'note': true,
    if (timer > 0) 'tm': timer,
    if (readAt != null) 'read': readAt,
    if (acks.isNotEmpty) 'acks': acks.toList(),
    if (sealed) 'sealed': true,
    if (voice > 0) 'voice': voice,
    if (clip != null) 'clip': clip,
    if (failed != null) 'failed': failed,
  };

  static ChatMsg? fromJson(Object? j) {
    if (j is! Map || j['from'] is! String || j['text'] is! String || j['mid'] is! num) return null;
    final from = j['from'] as String, to = j['to'] is String ? j['to'] as String : '*', mine = j['mine'] == true;
    return ChatMsg(
      from: from,
      to: to,
      mid: (j['mid'] as num).toInt(),
      text: j['text'] as String,
      t: (j['t'] as num?)?.toDouble() ?? 0,
      // (kept before conversations: the fleet's or a node's)
      conv: j['conv'] is String ? j['conv'] as String : (to == '*' ? chatFleet : (mine ? to : from)),
      mine: mine,
      rssi: (j['rssi'] as num?)?.toInt() ?? 0,
      pic: j['pic'] is String ? j['pic'] as String : null,
      lost: j['lost'] == true,
      note: j['note'] == true,
      timer: ((j['tm'] as num?)?.toInt() ?? 0).clamp(0, chatTimers.length - 1),
      readAt: (j['read'] as num?)?.toDouble(),
      acks: {if (j['acks'] is List) for (final a in j['acks'] as List) '$a'},
      sealed: j['sealed'] == true,
      voice: (j['voice'] as num?)?.toDouble() ?? 0,
      clip: j['clip'] is String ? j['clip'] as String : null,
      failed: j['failed'] is String ? j['failed'] as String : null,
    );
  }
}

/// A voice message's length as it reads: 0:07, 1:30.
String voiceLen(double secs) {
  final t = secs.round();
  return '${t ~/ 60}:${(t % 60).toString().padLeft(2, '0')}';
}

/// A voice message in a line (a list's preview, a notification): Voice, 0:07.
String voiceText(ChatMsg m) => 'Voice, ${voiceLen(m.voice)}';

/// A board's key as the board has it (a CHATKEY line): its fingerprint (the first 8 bytes, hex, of
/// the SHA-256 of its X25519 key and its ML-KEM identity key's hash), and when it changed the one it
/// changed to (not used until trusted).
class ChatKey {
  ChatKey(this.fp, {this.next, this.state = 'ok', this.pq, this.mlkem = false});
  final String fp;
  final String? next;
  final String state;

  /// Where the direct messages with that board are, as this board says (never kept here: the
  /// boards keep these keys in memory only): 'up' a key the two made with ML-KEM-768 on top of
  /// X25519, 'making' one being made, 'silent' that board did not answer the last exchange (away,
  /// or firmware from before ML-KEM: nothing goes to it), 'none' none yet; null: this board's
  /// firmware has none of it (its direct messages go under X25519).
  final String? pq;

  /// That board has answered a post-quantum exchange (it has ML-KEM): 'silent' is it away.
  final bool mlkem;
  bool get changed => state == 'changed';
  bool get postQuantum => pq == 'up';

  /// That board did not answer the last exchange for a post-quantum key.
  bool get silent => pq == 'silent';

  Map<String, dynamic> toJson() => {'fp': fp, if (next != null) 'next': next, 'state': state};
  static ChatKey? fromJson(Object? j) =>
      j is Map && j['fp'] is String ? ChatKey(j['fp'] as String, next: j['next'] is String ? j['next'] as String : null, state: '${j['state'] ?? 'ok'}') : null;
}

/// What a conversation is sealed with: nothing (the mesh has no key), the fleet key alone (the
/// fleet's room; any conversation on a board with no keys of its own), its own key (private), its
/// own key not here yet, or a board's key that changed and is not trusted.
enum ChatSeal { open, fleet, own, waiting, changed }

/// A picture arriving from the board: its bytes by offset (CHATPICD lines).
class _PicIn {
  final parts = <int, Uint8List>{};
  int gets = 0; // `chat picget` asked for it again
}

class TalkChat extends ChangeNotifier {
  TalkChat._();
  static final I = TalkChat._();

  /// A message's longest text: bytes of UTF-8 (chat_core.h CHAT_TEXT_MAX).
  static const textMax = 180;

  /// A picture's bytes up to the board in each `chat picdata` line (1024 in base64: the Recon's
  /// console takes 2200 a line).
  static const picLine = 768;

  /// Messages kept here, the newest.
  static const keep = 1000;

  /// No answer to `chat list` this long (s): the board's firmware has no CHAT.
  static const silentS = 5;

  /// How long an upload step waits for the board's answer (settable for tests).
  @visibleForTesting
  static Duration stepWait = const Duration(seconds: 4);

  /// A group's photo sent again after the info that put members in, this long after it: the
  /// group's new key reaches their boards first (settable for tests).
  @visibleForTesting
  static Duration photoAfterInfo = const Duration(seconds: 2);

  /// The messages, oldest first, every conversation's.
  final msgs = <ChatMsg>[];
  final _keys = <String>{};

  /// Messages deleted here (a conversation deleted, a disappearing one gone), by sender and mid,
  /// the newest last: the board's last few (`chat list`) do not bring them back. Ten times what a
  /// board keeps (CHAT_KEEP 20).
  static const goneKeep = 200;
  final _gone = <String>{};

  /// The conversations, by id; the fleet's room always.
  final convs = <String, ChatConv>{chatFleet: ChatConv(chatFleet)};

  /// The conversation whose thread is on view, or null.
  String? onView;

  /// Why the last one did not go (the board's ERR), or ''.
  String note = '';

  /// The board's firmware has CHAT: null until it answers (or stays silent).
  bool? supported;

  /// A message just heard (not one sent from here, nor one `chat list` gave again).
  void Function(ChatMsg m)? onNew;

  /// A picture on its way up to the board: how much of it is there (0..1); null with none.
  double? picUp;

  /// The board has keys of a conversation's own (it answered `chat keys`); false: its firmware is
  /// from before them (everything under the fleet key alone); null not known yet.
  bool? keysOn;

  /// The board's own key's fingerprint, and whether it could keep it (a full store makes a new one
  /// at every start).
  String? myFp;
  bool myKept = true;

  /// The boards' keys the board has, by node id.
  final keys = <String, ChatKey>{};

  /// The groups whose key the board has: their key's epoch, by conversation id ('g' and its id).
  final gkeys = <String, int>{};

  /// The groups whose key went to their members only under post-quantum keys, as the board says
  /// (CHATGKEY "pq"; firmware from before says nothing of it). Not kept here: `chat keys` says it.
  final gpq = <String>{};

  /// Boards on firmware from before post-quantum keys that sent this one something it did not take
  /// (CHATNOTE "old"): when (wall clock, s). Gone once that board answers for a key.
  final oldFw = <String, double>{};

  /// Messages of yours waiting for their conversation's key (oldest first): they go when it comes.
  final waiting = <ChatMsg>[];
  final _waitPics = <(String, Uint8List)>[];
  Set<String>? _listing; // the keys `chat keys` names (the rest are gone)
  bool _keysAsked = false;
  final _askedAt = <String, double>{};

  Future<bool> Function(String line) ask = (l) => Board.I.local ? Board.I.sendQuiet(l) : Board.I.send(l);
  Future<Directory> Function() folder = talkDir; // talk_dir.dart: on Linux the app's own data folder
  double Function() wall = () => clockNow();

  /// This node's id (the board's), for a group's members.
  String Function() self = () => Board.I.nodeId.toUpperCase();

  /// The chat's folder, once [load] (or a picture kept) found it: the pictures are in it ([picFile]).
  String? dir;

  bool _loaded = false;
  Timer? _silentT, _saveT, _expT;
  final _pics = <String, _PicIn>{};
  final _myPics = <int, String>{}; // mid -> file, for a picture of ours the board names (CHATPIC mine)
  final _myPhotos = <int, bool>{}; // mid -> said in its thread, for a group's photo of ours gone up
  final _rng = math.Random.secure();

  /// The conversations' photos, by conversation id: read once, from [load] or as they come, so a
  /// picture is drawn without reading a file.
  final _photos = <String, Uint8List>{};

  /// Conversation [c]'s photo to draw in place of its icon, or null: a direct message's whenever
  /// it has one, a group's while its info says it shows it.
  Uint8List? photoOf(ChatConv c) {
    if (c.photo == null || c.fleet || (c.group && c.icon != chatPhotoIcon)) return null;
    return _photos[c.id];
  }

  /// The answer an upload step waits for (a line matching [_waitFor], or an ERR chat).
  Completer<String>? _wait;
  RegExp? _waitFor;

  /// Every conversation's unread messages.
  int get unread => convs.values.fold(0, (s, c) => s + c.unread);

  /// The conversations, the fleet's room first, then the latest first (by their newest message's
  /// place in [msgs], which is in time order: two at the same second keep the one heard later
  /// above).
  List<ChatConv> get ordered {
    final last = <String, int>{};
    for (var i = 0; i < msgs.length; i++) {
      last[msgs[i].conv] = i;
    }
    final l = convs.values.where((c) => !c.fleet && !c.hidden).toList()..sort((a, b) => (last[b.id] ?? -1).compareTo(last[a.id] ?? -1));
    return [convs[chatFleet]!, ...l];
  }

  /// Conversation [id] to draw: as it is, or a stand-in (not kept) once it was deleted, so a
  /// screen still on it while it closes does not bring it back. ([conv] makes one.)
  ChatConv peek(String id) => convs[id] ?? ChatConv(id);

  /// A message deleted here: not taken again (the newest [goneKeep] of them).
  void _bury(String key) {
    _keys.remove(key);
    _gone
      ..remove(key)
      ..add(key);
    while (_gone.length > goneKeep) {
      _gone.remove(_gone.first);
    }
  }

  /// A message here already, or deleted here.
  bool _had(String key) => _keys.contains(key) || _gone.contains(key);

  /// A conversation's messages, oldest first, then yours waiting for its key.
  List<ChatMsg> thread(String id) => [
    for (final m in msgs)
      if (m.conv == id) m,
    for (final m in waiting)
      if (m.conv == id) m,
  ];

  /// A conversation's newest message, or null.
  ChatMsg? last(String id) {
    for (final m in msgs.reversed) {
      if (m.conv == id) return m;
    }
    return null;
  }

  Future<void> load() async {
    Board.I.ctl.onChat = line;
    if (_loaded) return;
    _loaded = true;
    try {
      final d = await folder();
      dir = d.path;
      final f = File('${d.path}/chat.json');
      if (await f.exists()) {
        final j = jsonDecode(await f.readAsString());
        // before conversations the file was the messages alone
        final ms = j is List ? j : (j is Map ? j['msgs'] : null);
        if (j is Map && j['convs'] is List) {
          for (final e in j['convs'] as List) {
            final c = ChatConv.fromJson(e);
            if (c != null) convs[c.id] = c;
          }
        }
        if (j is Map && j['gone'] is List) {
          for (final k in j['gone'] as List) {
            if (k is String) _bury(k);
          }
        }
        if (ms is List) {
          for (final e in ms) {
            final m = ChatMsg.fromJson(e);
            if (m != null && !_gone.contains(m.key) && _keys.add(m.key)) {
              msgs.add(m);
              convs.putIfAbsent(m.conv, () => ChatConv(m.conv));
            }
          }
        }
        if (j is Map && j['waiting'] is List) {
          for (final e in j['waiting'] as List) {
            final m = ChatMsg.fromJson(e);
            if (m != null) {
              waiting.add(ChatMsg(from: m.from, to: m.to, mid: 0, text: m.text, t: m.t, conv: m.conv, mine: true, timer: m.timer, waiting: true));
            }
          }
        }
        // the keys as the board last said them (it says them again once it is here: refresh)
        final k = j is Map ? j['keys'] : null;
        if (k is Map && keysOn == null) {
          keysOn = k['on'] == true ? true : (k['on'] == false ? false : null);
          myFp = k['me'] is String ? k['me'] as String : null;
          myKept = k['kept'] != false;
          if (k['peers'] is Map) {
            for (final e in (k['peers'] as Map).entries) {
              final v = ChatKey.fromJson(e.value);
              if (v != null) keys['${e.key}'] = v;
            }
          }
          if (k['groups'] is Map) {
            for (final e in (k['groups'] as Map).entries) {
              if (e.value is num) gkeys['${e.key}'] = (e.value as num).toInt();
            }
          }
        }
      }
      // the photos, read once: drawn from memory
      for (final c in convs.values) {
        final p = c.photo;
        if (p == null) continue;
        try {
          _photos[c.id] = await File('${d.path}/$p').readAsBytes();
        } catch (_) {
          c.photo = null; // (its file gone)
        }
      }
    } catch (_) {}
    _expire();
    _armExpiry();
    notifyListeners();
  }

  /// A picture's file, by its name in a message ([ChatMsg.pic]); null before the folder is known.
  File? picFile(String name) => dir == null ? null : File('$dir/$name');

  /// The chat on view: the board's last few asked again, its groups, and whether it has CHAT.
  Future<void> refresh() async {
    if (!Board.I.attached) return;
    _silentT?.cancel();
    _silentT = Timer(const Duration(seconds: silentS), () {
      if (supported != true) {
        supported = false;
        notifyListeners();
      }
    });
    await _say('chat list');
    await _say('chat groups');
    _listing = <String>{};
    _keysAsked = true;
    await _say('chat keys');
  }

  /// What conversation [c] is sealed with ([fleetOpen]: the mesh has no key).
  ChatSeal sealOf(ChatConv c, {bool fleetOpen = false}) {
    if (c.fleet || keysOn != true) return fleetOpen ? ChatSeal.open : ChatSeal.fleet;
    if (c.group) return (gkeys[c.id] ?? 0) > 0 ? ChatSeal.own : ChatSeal.waiting;
    final k = keys[c.id];
    if (k == null || myFp == null) return ChatSeal.waiting;
    return k.changed ? ChatSeal.changed : ChatSeal.own;
  }

  /// The safety code of a direct message with [node]: both boards' keys (the new one when it
  /// changed), the same on both ends: eight groups of five digits. Null without both.
  String? safetyCode(String node) {
    final k = keys[node.toUpperCase()], mine = myFp;
    final theirs = k == null ? null : (k.changed ? k.next : k.fp);
    if (mine == null || theirs == null || mine.length != 16 || theirs.length != 16) return null;
    final hex = ([mine.toLowerCase(), theirs.toLowerCase()]..sort()).join();
    return [for (var i = 0; i < 32; i += 4) int.parse(hex.substring(i, i + 4), radix: 16).toString().padLeft(5, '0')].join(' ');
  }

  /// Node [node]'s key asked for again (once a minute at most): a direct message's thread opened
  /// with no key yet.
  Future<void> askKey(String node, {bool again = false}) async {
    final id = node.toUpperCase(), now = wall();
    if (keysOn != true || !Board.I.attached || (!again && now - (_askedAt[id] ?? -1e9) < 60)) return;
    _askedAt[id] = now;
    await _say('chat ask $id');
  }

  /// Node [node]'s new key trusted (its safety code compared): the board uses it from now on. The
  /// board takes it only with the fingerprint shown ([ChatKey.next]): a key heard after the code was
  /// compared is not the one trusted.
  Future<bool> trust(String node) async {
    final id = node.toUpperCase(), next = keys[id]?.next;
    if (next == null) return false;
    return _say('chat trust $id $next');
  }

  /// What waits for conversation [id]'s key, sent now that it came.
  void _flush(String id) {
    final go = [
      for (final m in waiting)
        if (m.conv == id) m,
    ];
    final pics = [
      for (final p in _waitPics)
        if (p.$1 == id) p,
    ];
    if (go.isEmpty && pics.isEmpty) return;
    waiting.removeWhere((m) => m.conv == id);
    _waitPics.removeWhere((p) => p.$1 == id);
    _save();
    notifyListeners();
    final c = conv(id);
    unawaited(() async {
      for (final m in go) {
        await _say('chat ${c.to} ${base64Encode(utf8.encode(m.text))}${_timerArg(c)}${_mark(c)}');
      }
      for (final p in pics) {
        await sendPic(id, p.$2);
      }
    }());
  }

  /// A message waiting for its key taken back (never sent).
  void unwait(ChatMsg m) {
    if (!waiting.remove(m)) return;
    _save();
    notifyListeners();
  }

  /// Your message [mid] (or picture) the board gave up on, [why] ([ChatMsg.failed]): marked not sent.
  void _notSent(int mid, String why) {
    for (final m in msgs.reversed) {
      if (!m.mine || m.mid != mid) continue;
      if (m.failed != why) {
        m.failed = why;
        _save();
        notifyListeners();
      }
      return;
    }
  }

  /// Your message [m] that did not go ([ChatMsg.failed]) sent again: a new one in its place, shown
  /// once the board says it went. False when it could not go ([note] says why).
  Future<bool> again(ChatMsg m) async {
    if (!m.mine || m.failed == null) return false;
    Uint8List? jpg;
    if (m.pic != null) {
      try {
        jpg = await picFile(m.pic!)?.readAsBytes();
      } catch (_) {}
      if (jpg == null) {
        note = 'That picture is no longer on this device';
        notifyListeners();
        return false;
      }
    }
    if (!(jpg != null ? await sendPic(m.conv, jpg) : await send(m.conv, m.text))) return false;
    if (msgs.remove(m)) {
      _drop(m);
      _bury(m.key); // (the board's last few do not bring it back)
      _save();
      notifyListeners();
    }
    return true;
  }

  /// Conversation [c] cannot seal yet: [text] (or a picture) waits, and its key is asked for (a
  /// node's), or made (a group's: its info sent again, its key made with it on the board).
  void _hold(ChatConv c, {String? text, Uint8List? pic}) {
    if (text != null) {
      waiting.add(ChatMsg(from: self(), to: c.dm ? c.id : '*', mid: 0, text: text, t: wall(), conv: c.id, mine: true, timer: c.timer, waiting: true));
      _save();
    }
    if (pic != null) _waitPics.add((c.id, pic));
    note = '';
    notifyListeners();
    if (c.dm) {
      _askedAt.remove(c.id);
      unawaited(askKey(c.id));
    } else if (c.group && wall() - (_askedAt[c.id] ?? -1e9) > 10) {
      _askedAt[c.id] = wall();
      unawaited(update(c)); // the same info, its version on: the board makes the group's key with it
    }
  }


  /// A CHAT line or a reply to `chat` (recon_ctl.dart), at [t] (wall clock, s).
  void line(String l, double t) {
    if (_keysAsked && l.startsWith('ERR usage: chat')) {
      // firmware from before keys of a conversation's own: everything under the fleet key alone
      _answered();
      _keysAsked = false;
      _listing = null;
      keysOn = false;
      keys.clear();
      gkeys.clear();
      gpq.clear();
      myFp = null;
      notifyListeners();
      return;
    }
    final w = _wait;
    final err = l.startsWith('ERR chat') || l.startsWith('ERR usage: chat');
    if (w != null && !w.isCompleted && (_waitFor!.hasMatch(l) || err)) {
      _answered();
      w.complete(l);
      if (!err) return;
    }
    if (l.startsWith('CHATPICD ')) {
      final j = _json(l, 9);
      final from = j?['from'], mid = j?['mid'], o = j?['o'], b = j?['b'];
      if (from is! String || mid is! num || o is! num || b is! String) return;
      final key = '${from.toUpperCase()}/${mid.toInt()}';
      if (_gone.contains(key)) return; // (one deleted here)
      final p = _pics.putIfAbsent(key, _PicIn.new);
      try {
        p.parts[o.toInt()] = base64Decode(b);
      } catch (_) {}
      return;
    }
    if (l.startsWith('CHATPIC ')) {
      final j = _json(l, 8);
      if (j != null) unawaited(_pic(j, t));
      return;
    }
    if (l.startsWith('CHATINFO ')) {
      final j = _json(l, 9);
      if (j != null) _info(j, t);
      return;
    }
    if (l.startsWith('CHATACK ')) {
      final j = _json(l, 8);
      final mid = j?['mid'], by = j?['by'];
      if (mid is! num || by is! String) return;
      _answered();
      for (final m in msgs.reversed) {
        if (m.mine && m.mid == mid.toInt()) {
          if (m.acks.add(by.toUpperCase())) {
            _save();
            notifyListeners();
          }
          break;
        }
      }
      return;
    }
    if (l.startsWith('CHATPICST ')) return; // (the board's own bookkeeping: its rounds)
    if (l.startsWith('CHATKEY ')) {
      final j = _json(l, 8);
      final id = j?['id'], fp = j?['fp'], st = j?['state'];
      if (id is! String || fp is! String || st is! String) return;
      _answered();
      keysOn = true;
      final n = id.toUpperCase();
      if (st.startsWith('me')) {
        myFp = fp;
        myKept = st == 'me';
      } else {
        keys[n] = ChatKey(
          fp,
          next: j?['next'] is String ? j!['next'] as String : null,
          state: st,
          pq: j?['pq'] is String ? j!['pq'] as String : null,
          mlkem: j?['mlkem'] == 1,
        );
        if (j?['mlkem'] == 1) oldFw.remove(n); // (it answered for a key: updated)
        _listing?.add(n);
        if (st != 'changed') _flush(n);
      }
      _save();
      notifyListeners();
      return;
    }
    if (l.startsWith('CHATGKEY ')) {
      final j = _json(l, 9);
      final g = j?['g'], ep = j?['epoch'];
      if (g is! String || ep is! num) return;
      _answered();
      keysOn = true;
      final id = 'g${g.toUpperCase()}';
      if (ep > 0) {
        gkeys[id] = ep.toInt();
        if (j?['pq'] == 1) {
          gpq.add(id);
        } else {
          gpq.remove(id);
        }
        _listing?.add(id);
        _flush(id);
      } else {
        gkeys.remove(id);
        gpq.remove(id);
      }
      _save();
      notifyListeners();
      return;
    }
    if (l.startsWith('OK chat keys')) {
      _answered();
      keysOn = true;
      _keysAsked = false;
      final seen = _listing;
      _listing = null;
      if (seen != null) {
        keys.removeWhere((k, _) => !seen.contains(k));
        gkeys.removeWhere((k, _) => !seen.contains(k));
        gpq.removeWhere((k) => !seen.contains(k));
      }
      _save();
      notifyListeners();
      return;
    }
    if (l.startsWith('CHATNOTE ')) {
      final j = _json(l, 9);
      final id = j?['id'], why = j?['why'], mid = j?['mid'] ?? j?['pic'];
      if (id is! String || why is! String) return;
      _answered();
      if (why == 'old') {
        // a board on firmware from before post-quantum keys: what it sent was not taken
        oldFw[id.toUpperCase()] = t > 0 ? t : wall();
        notifyListeners();
      } else if (mid is num) {
        _notSent(mid.toInt(), why);
      }
      return;
    }

    if (l.startsWith('CHAT ')) {
      final j = _json(l, 5);
      if (j == null) return;
      _answered();
      final from = j['from'], text = j['text'], mid = j['mid'];
      if (from is! String || text is! String || mid is! num) return;
      final f = from.toUpperCase(), to = j['to'] is String ? (j['to'] as String).toUpperCase() : '*';
      final mine = j['mine'] == 1 || j['mine'] == true;
      final failed = mine && j['failed'] is String ? j['failed'] as String : null;
      final added = _add(
        ChatMsg(
          from: f,
          to: to,
          mid: mid.toInt(),
          text: text,
          t: t > 0 ? t : wall(),
          conv: _convOf(j, f, to, mine),
          mine: mine,
          rssi: (j['rssi'] as num?)?.toInt() ?? 0,
          timer: _tm(j),
          sealed: j['sealed'] == 1 || j['sealed'] == true,
          failed: failed,
        ),
        old: j['old'] == 1 || j['old'] == true,
      );
      if (!added && failed != null) _notSent(mid.toInt(), failed); // (had it: `chat list` saying it did not go)
      return;
    }
    if (l.startsWith('OK chat groups')) {
      _answered();
      _syncGroups({
        for (final g in l.split(' ').skip(3))
          if (g.length == 7) 'g${g.substring(1).toUpperCase()}',
      });
      return;
    }
    if (l.startsWith('OK chat')) {
      _answered();
      if (note.isNotEmpty) note = '';
      notifyListeners();
    } else if (l.startsWith('ERR chat')) {
      _answered();
      note = l.replaceFirst(RegExp(r'^ERR chat:?\s*'), '');
      if (l.contains('no key for that')) {
        // what this app had of the keys was behind the board's: asked again
        note = 'Its key is not on the board yet: asked for it. Send it again once the badge says Private.';
        _listing = <String>{};
        unawaited(_say('chat keys'));
      }
      notifyListeners();
    } else if (l.startsWith('ERR usage: chat')) {
      _answered();
      note = "The board did not take that: its firmware's CHAT is older than this app's";
      notifyListeners();
    }
  }

  Map<String, dynamic>? _json(String l, int at) {
    try {
      return (jsonDecode(l.substring(at)) as Map).cast<String, dynamic>();
    } catch (_) {
      return null;
    }
  }

  int _tm(Map<String, dynamic> j) => ((j['tm'] as num?)?.toInt() ?? 0).clamp(0, chatTimers.length - 1);

  /// A line's conversation: its group, the fleet's room, or the other node of a direct message.
  String _convOf(Map<String, dynamic> j, String from, String to, bool mine) {
    final g = j['g'];
    if (g is String && g.length == 6) return 'g${g.toUpperCase()}';
    if (to == '*') return chatFleet;
    return mine ? to : from;
  }

  /// A message in, once: kept, saved, counted when it was heard (not this node's) off view.
  bool _add(ChatMsg m, {required bool old}) {
    if (_gone.contains(m.key) || !_keys.add(m.key)) return false; // had it (a `chat list` again, a copy), or deleted it
    final c = convs.putIfAbsent(m.conv, () => ChatConv(m.conv))..hidden = false; // (someone wrote in it)
    msgs.add(m);
    if (old) msgs.sort((a, b) => a.t.compareTo(b.t));
    if (!m.mine && !m.note) {
      if (onView == m.conv) {
        m.readAt = wall(); // on view: read now (its timer runs)
      } else {
        c.unread++;
      }
      if (!old) onNew?.call(m);
    }
    while (msgs.length > keep) {
      final gone = msgs.removeAt(0);
      _keys.remove(gone.key);
      _drop(gone);
    }
    if (m.mine) note = '';
    _armExpiry();
    _save();
    notifyListeners();
    return true;
  }

  /// A CHATINFO line: a conversation's info (a group's name, icon, members; a timer), and what
  /// changed said in its thread.
  void _info(Map<String, dynamic> j, double t) {
    final from = j['from'], mid = j['mid'], b = j['b'];
    if (from is! String || mid is! num || b is! String) return;
    _answered();
    ChatInfo? i;
    try {
      i = ChatInfo.decode(base64Decode(b));
    } catch (_) {
      i = null;
    }
    if (i == null) return;
    final f = from.toUpperCase(), to = j['to'] is String ? (j['to'] as String).toUpperCase() : '*';
    final mine = j['mine'] == 1 || j['mine'] == true, old = j['old'] == 1 || j['old'] == true;
    final id = _convOf(j, f, to, mine);
    if (_had('$f/${mid.toInt()}')) return;
    final c = convs.putIfAbsent(id, () => ChatConv(id));
    final fresh = c.ver == 0 && c.members.isEmpty && c.name.isEmpty;
    if (!fresh && i.ver < c.ver) return; // an older one (a replay after an update)
    final said = _changes(c, i, mine ? 'You' : '@$f', fresh: fresh);
    c
      ..ver = i.ver
      ..timer = i.timer;
    if (c.group) {
      if (i.icon == chatPhotoIcon && c.icon != chatPhotoIcon) c.iconWas = c.icon; // (taking the photo away goes back to it)
      if (i.icon != chatPhotoIcon && c.photo != null && i.ver > c.photoVer) _dropPhoto(c, ver: i.ver); // another icon after it
      c
        ..name = i.name
        ..icon = i.icon
        ..colour = i.colour
        ..members = i.members
        ..left = !i.members.contains(self());
    }
    final at = t > 0 ? t : wall();
    _add(ChatMsg(from: f, to: to, mid: mid.toInt(), text: said, t: at, conv: id, mine: mine, note: true), old: old);
  }

  /// What an info changes, in a line (a node as @ and its id: the thread says its name); '' when
  /// nothing a person would see changed.
  String _changes(ChatConv c, ChatInfo i, String who, {required bool fresh}) {
    final parts = <String>[];
    final me = self();
    if (c.group) {
      if (fresh) {
        parts.add('$who made the group${i.name.isEmpty ? '' : ' "${i.name}"'}');
      } else {
        if (i.name != c.name) parts.add(i.name.isEmpty ? "$who took the group's name away" : '$who named the group "${i.name}"');
        if (i.icon != c.icon && c.icon == chatPhotoIcon) {
          parts.add("$who took the group's photo away");
        } else if ((i.icon != c.icon && i.icon != chatPhotoIcon) || i.colour != c.colour) {
          parts.add("$who changed the group's icon"); // (a photo says it was set as it comes)
        }
        final added = i.members.where((m) => !c.members.contains(m)).toList();
        final gone = c.members.where((m) => !i.members.contains(m)).toList();
        if (added.isNotEmpty) parts.add('$who added ${added.map((m) => m == me ? 'you' : '@$m').join(', ')}');
        final whoId = who == 'You' ? me : who.substring(1);
        if (gone.length == 1 && gone.single == whoId) {
          parts.add('$who left');
        } else if (gone.isNotEmpty) {
          parts.add('$who took out ${gone.map((m) => m == me ? 'you' : '@$m').join(', ')}');
        }
      }
    }
    if (i.timer != c.timer) {
      parts.add(i.timer == 0 ? '$who turned disappearing messages off' : '$who set disappearing messages to ${chatTimerNames[i.timer]}');
    }
    return parts.join('. ');
  }

  /// The groups the board is in, as `chat groups` says: each group this node is in and the board
  /// is not is joined on it (a board flashed again, or another board on this app).
  void _syncGroups(Set<String> onBoard) {
    final me = self();
    for (final c in convs.values) {
      if (c.group && !c.left && c.members.contains(me) && !onBoard.contains(c.id)) unawaited(_say('chat join ${c.id}'));
    }
  }

  /// A CHATPIC line: a picture of ours gone out, one heard whole (its bytes came before it), or
  /// one lost.
  Future<void> _pic(Map<String, dynamic> j, double t) async {
    final from = j['from'], mid = j['mid'];
    if (from is! String || mid is! num) return;
    _answered();
    final f = from.toUpperCase(), id = mid.toInt(), key = '$f/$id';
    final old = j['old'] == 1 || j['old'] == true, mine = j['mine'] == 1 || j['mine'] == true;
    final failed = mine && j['failed'] is String ? j['failed'] as String : null;
    if (_had(key)) {
      if (failed != null) _notSent(id, failed); // (`chat list` saying it did not go)
      return;
    }
    final to = j['to'] is String ? (j['to'] as String).toUpperCase() : '*';
    final at = t > 0 ? t : wall();
    final rssi = (j['rssi'] as num?)?.toInt() ?? 0, tm = _tm(j), conv = _convOf(j, f, to, mine);
    final sealed = j['sealed'] == 1 || j['sealed'] == true;
    if (j['lost'] == 1 || j['lost'] == true) {
      _pics.remove(key);
      _add(ChatMsg(from: f, to: to, mid: id, text: '', t: at, conv: conv, rssi: rssi, lost: true, timer: tm), old: old);
      return;
    }
    if (mine) {
      final said = _myPhotos.remove(id);
      if (said != null) {
        // the group's photo gone out: its thread says so (sent again for a member put in: nothing)
        if (said) {
          _add(ChatMsg(from: f, to: to, mid: id, text: "You set the group's photo", t: at, conv: conv, mine: true, note: true, sealed: sealed), old: old);
        } else {
          _bury(key);
        }
        return;
      }
      _add(ChatMsg(from: f, to: to, mid: id, text: '', t: at, conv: conv, mine: true, pic: _myPics.remove(id), timer: tm, sealed: sealed, failed: failed), old: old);
      return;
    }
    final size = (j['size'] as num?)?.toInt() ?? 0;
    final p = _pics[key];
    final bytes = p == null ? null : _whole(p, size);
    if (bytes == null) {
      // its bytes did not all come (a line lost on the way, or `chat list` naming one from
      // before): asked again, twice at most
      final again = _pics.putIfAbsent(key, _PicIn.new);
      if (again.gets < 2 && size > 0) {
        again.gets++;
        again.parts.clear();
        await _say('chat picget $f $id');
      }
      return;
    }
    _pics.remove(key);
    final mark = chatPhotoMarkOf(bytes);
    if (mark != null && mark.conv == conv) {
      // this group's photo: the group's picture, never a message
      final said = ChatMsg(from: f, to: to, mid: id, text: "@$f set the group's photo", t: at, conv: conv, rssi: rssi, note: true, sealed: sealed);
      await _photoIn(this.conv(conv), bytes, mark.ver, said, old: old);
      return;
    }
    final name = 'pics/$f-$id.jpg';
    if (!await _write(name, bytes)) return;
    _add(ChatMsg(from: f, to: to, mid: id, text: '', t: at, conv: conv, rssi: rssi, pic: name, timer: tm, sealed: sealed), old: old);
  }

  /// Group [c]'s photo come, marked for [ver] of its info: taken when it is newer than the one it
  /// has, and [said] in its thread, unless it is the same picture again (sent again for a member
  /// put in). An older one goes, and is not asked for again.
  Future<void> _photoIn(ChatConv c, Uint8List jpg, int ver, ChatMsg said, {required bool old}) async {
    if (ver < c.photoVer || (ver == c.photoVer && c.photo != null)) {
      _bury(said.key);
      return;
    }
    final had = _photos[c.id];
    final same = had != null && listEquals(chatPhotoUnmark(had), chatPhotoUnmark(jpg));
    final name = 'photos/${c.id}-$ver.jpg';
    if (!await _write(name, jpg)) return;
    _setPhoto(c, name, jpg, ver);
    if (same) {
      _bury(said.key);
    } else {
      _add(said, old: old);
    }
  }

  /// Conversation [c]'s photo is now [name] (its file, written) of [jpg]: drawn from memory, the
  /// file before it gone.
  void _setPhoto(ChatConv c, String name, Uint8List jpg, int ver) {
    final was = c.photo;
    if (was != null && was != name) unawaited(_delete(was));
    c
      ..photo = name
      ..photoVer = ver;
    _photos[c.id] = jpg;
    _save();
    notifyListeners();
  }

  /// Conversation [c]'s photo gone (an info with another icon after it, [ver]: what came before
  /// that never brings it back), its file with it.
  void _dropPhoto(ChatConv c, {int ver = 0}) {
    final was = c.photo;
    if (was != null) unawaited(_delete(was));
    c
      ..photo = null
      ..photoVer = math.max(c.photoVer, ver);
    _photos.remove(c.id);
    _save();
    notifyListeners();
  }

  /// The picture's bytes when every one of [size] came, in order; null else.
  Uint8List? _whole(_PicIn p, int size) {
    if (size <= 0 || size > chatPicMax) return null;
    final out = Uint8List(size);
    var o = 0;
    while (o < size) {
      final part = p.parts[o];
      if (part == null || part.isEmpty || o + part.length > size) return null;
      out.setRange(o, o + part.length, part);
      o += part.length;
    }
    return out;
  }

  void _answered() {
    _silentT?.cancel();
    _silentT = null;
    supported = true;
  }

  ChatConv conv(String id) => convs.putIfAbsent(id, () => ChatConv(id));

  /// The timer argument for conversation [c] ('' off).
  String _timerArg(ChatConv c) => c.timer > 0 ? ' ${c.timer}' : '';

  /// A DM's or a group's line ends with "!" on a board with keys: refused there rather than sent
  /// under the fleet key alone (whatever app the board had before, or a board just restarted).
  String _mark(ChatConv c) => keysOn == true && !c.fleet ? ' !' : '';

  /// Sends [text] in conversation [id]. False when it cannot go ([note] says why); the message
  /// shows once the board says it went (its own CHAT line).
  Future<bool> send(String id, String text) async {
    final s = text.trim();
    if (s.isEmpty) return false;
    final bytes = utf8.encode(s);
    if (bytes.length > textMax) {
      note = 'Too long: $textMax bytes at most (${bytes.length} now)';
      notifyListeners();
      return false;
    }
    if (!Board.I.attached) {
      note = 'No board: a message goes out over its radio';
      notifyListeners();
      return false;
    }
    final c = conv(id);
    if (c.left) {
      note = 'You are no longer in this group';
      notifyListeners();
      return false;
    }
    if (_holds(c)) {
      _hold(c, text: s);
      return true;
    }
    note = '';
    return _say('chat ${c.to} ${base64Encode(bytes)}${_timerArg(c)}${_mark(c)}');
  }

  /// Conversation [c] has a key of its own to come (the board has keys) and it is not here yet:
  /// what is sent in it waits. (A node whose key changed still gets what is sent, under the key
  /// first heard, until the new one is trusted.)
  bool _holds(ChatConv c) => sealOf(c) == ChatSeal.waiting;

  /// Sends the picture [jpg] (talk_pic.dart's chatPicture) in conversation [id]: up to the board a
  /// piece at a time, then out over the mesh. False when it did not go ([note] says why); it
  /// shows once the board says it went (its CHATPIC line).
  Future<bool> sendPic(String id, Uint8List jpg) async {
    if (picUp != null) return false; // one at a time
    if (jpg.isEmpty || jpg.length > chatPicMax) {
      note = 'The picture is too big for the mesh';
      notifyListeners();
      return false;
    }
    if (!Board.I.attached) {
      note = 'No board: a picture goes out over its radio';
      notifyListeners();
      return false;
    }
    final c = conv(id);
    if (_holds(c)) {
      _hold(c, pic: jpg);
      note = 'The picture goes once ${c.group ? "the group's" : "the node's"} key comes';
      notifyListeners();
      return true;
    }
    return _upload(c, jpg);
  }

  /// Picture [jpg] up to the board a piece at a time, then out in conversation [c]. A group's photo
  /// ([photo]: its file here, kept already) goes with no timer, as the group's picture rather than
  /// a message ([again]: sent again for a member put in, said nowhere).
  Future<bool> _upload(ChatConv c, Uint8List jpg, {String? photo, bool again = false}) async {
    if (picUp != null) return false; // one at a time
    picUp = 0;
    note = '';
    notifyListeners();
    try {
      final begun = RegExp(r'^OK chat picbegin (\d+)');
      var r = await _step('chat picbegin ${c.to} ${jpg.length}${photo == null ? _timerArg(c) : ''}${_mark(c)}', begun);
      final b = r == null ? null : begun.firstMatch(r);
      // firmware from before pictures takes `picbegin` for a node's id (0.2.266 to 0.2.268)
      if (b == null && r != null && (r.startsWith('ERR usage') || r.contains('six-digit'))) {
        return _failed(r, why: "${Board.I.whoCap}'s firmware cannot send pictures yet: update it under Fleet > Firmware");
      }
      if (b == null) return _failed(r);
      final mid = int.parse(b.group(1)!);
      final data = RegExp(r'^OK chat picdata (\d+)|^ERR chat: expected offset (\d+)');
      var off = 0, misses = 0;
      while (off < jpg.length) {
        final end = math.min(off + picLine, jpg.length);
        r = await _step('chat picdata $off ${base64Encode(jpg.sublist(off, end))}', data);
        final d = r == null ? null : data.firstMatch(r);
        if (d == null) {
          if (r != null || ++misses > 3) return _failed(r); // an ERR, or no answer four times
          continue; // no answer: the same piece again (a board that had it says where it is)
        }
        off = int.parse((d.group(1) ?? d.group(2))!);
        picUp = off / jpg.length;
        notifyListeners();
      }
      if (photo != null) {
        _myPhotos[mid] = !again;
      } else {
        final name = 'pics/${self()}-$mid.jpg';
        if (!await _write(name, jpg)) return _failed(null, why: 'The picture could not be kept on this device');
        _myPics[mid] = name;
      }
      r = await _step('chat picsend', RegExp(r'^OK chat pic (\d+)'));
      if (r == null || !r.startsWith('OK')) {
        _myPhotos.remove(mid);
        final name = _myPics.remove(mid);
        if (name != null) unawaited(_delete(name));
        return _failed(r, why: photo != null && r == null ? "The board did not answer: the group's photo did not go" : null);
      }
      return true;
    } finally {
      picUp = null;
      notifyListeners();
    }
  }

  /// One upload step: [cmd] sent, its answer (a line matching [want], or an ERR chat); null with
  /// none in [stepWait].
  Future<String?> _step(String cmd, RegExp want) async {
    final c = Completer<String>();
    _wait = c;
    _waitFor = want;
    try {
      if (!await _say(cmd)) return null;
      return await c.future.timeout(stepWait);
    } on TimeoutException {
      return null;
    } finally {
      if (identical(_wait, c)) {
        _wait = null;
        _waitFor = null;
      }
    }
  }

  bool _failed(String? r, {String? why}) {
    note = why ?? (r == null ? 'The board did not answer: the picture did not go' : r.replaceFirst(RegExp(r'^ERR (usage: )?chat:?\s*'), ''));
    notifyListeners();
    return false;
  }

  /// [why] said where the line to type is (a picture that could not be read).
  void say(String why) {
    note = why;
    notifyListeners();
  }

  /// A direct message with node [node]: its conversation (made when there is none).
  ChatConv dmWith(String node) {
    final c = conv(node.toUpperCase());
    notifyListeners();
    return c;
  }

  /// A new group of [members] (this node too), named [name], with [icon] and [colour]: its
  /// conversation, its info sent to them. Null when it could not go ([note] says why).
  Future<ChatConv?> newGroup(String name, int icon, int colour, List<String> members) async {
    final me = self();
    final all = {me, ...members.map((m) => m.toUpperCase())}.toList();
    if (all.length > ChatInfo.membersMax) {
      note = 'A group has ${ChatInfo.membersMax} members at most';
      notifyListeners();
      return null;
    }
    final id = 'g${[for (var i = 0; i < 3; i++) _rng.nextInt(256).toRadixString(16).padLeft(2, '0')].join().toUpperCase()}';
    final c = conv(id);
    final i = ChatInfo(ver: 1, icon: icon, colour: colour, members: all, name: _clipName(name));
    if (!await _sayInfo(c, i)) {
      convs.remove(id);
      notifyListeners();
      return null;
    }
    return c;
  }

  /// Conversation [c]'s info changed: a group's name, icon, colour or members (to its members);
  /// any conversation's timer (to whoever is in it); a node's name here only.
  Future<bool> update(ChatConv c, {String? name, int? icon, int? colour, int? timer, List<String>? members}) async {
    if (c.dm && name != null && icon == null && colour == null && timer == null) {
      c.name = _clipName(name);
      _save();
      notifyListeners();
      return true;
    }
    if (c.dm && (icon != null || colour != null)) {
      if (icon != null && c.photo != null) _dropPhoto(c); // an icon picked, in place of its photo
      c
        ..icon = icon ?? c.icon
        ..colour = colour ?? c.colour; // a node's icon: here only
      _save();
      notifyListeners();
      if (timer == null && name == null) return true;
    }
    final i = ChatInfo(
      ver: c.ver + 1,
      icon: c.group ? (icon ?? c.icon) : 0,
      colour: c.group ? (colour ?? c.colour) : 0,
      timer: timer ?? c.timer,
      members: c.group ? (members ?? c.members) : [],
      name: c.group ? _clipName(name ?? c.name) : '',
    );
    if (c.dm && name != null) c.name = _clipName(name);
    final added = c.group && members != null && members.any((m) => !c.members.contains(m));
    final ok = await _sayInfo(c, i);
    if (ok && added && i.icon == chatPhotoIcon && _photos[c.id] != null) unawaited(_photoAgain(c, i.ver));
    return ok;
  }

  /// [jpg] (chat_photo.dart's chatPhotoCrop) as conversation [c]'s photo, in place of its icon: a
  /// direct message's here only; a group's to its members, its info and then the photo (a few
  /// seconds on the mesh). False when it could not be ([note] says why).
  Future<bool> setPhoto(ChatConv c, Uint8List jpg) async {
    if (c.fleet) return false;
    if (jpg.isEmpty || jpg.length > chatPhotoMax) return _failed(null, why: 'That photo is too big for the mesh');
    if (c.dm) {
      final name = 'photos/${c.id}-${_rng.nextInt(1 << 30)}.jpg'; // a new name each time: the one before goes
      if (!await _write(name, jpg)) return _failed(null, why: 'The photo could not be kept on this device');
      _setPhoto(c, name, jpg, 0);
      return true;
    }
    if (c.left) return _failed(null, why: 'You are no longer in this group');
    if (!Board.I.attached) return _failed(null, why: "No board: a group's photo goes out over its radio");
    if (picUp != null) return _failed(null, why: 'A picture is going up to the board: one at a time');
    if (_holds(c)) return _failed(null, why: "The group's key is not here yet: its photo can go once it comes");
    final ver = c.ver + 1;
    final marked = chatPhotoMark(jpg, c.id, ver);
    final i = ChatInfo(ver: ver, icon: chatPhotoIcon, colour: c.colour, timer: c.timer, members: c.members, name: c.name);
    if (!await _sayInfo(c, i)) return false;
    if (c.icon != chatPhotoIcon) c.iconWas = c.icon;
    final name = 'photos/${c.id}-$ver.jpg';
    if (!await _write(name, marked)) return _failed(null, why: 'The photo could not be kept on this device');
    _setPhoto(c, name, marked, ver);
    return _upload(c, marked, photo: name);
  }

  /// Conversation [c]'s photo taken away: its icon again (a group's, the one it had before the
  /// photo, to its members).
  Future<bool> removePhoto(ChatConv c) async {
    if (c.dm || (c.group && c.icon != chatPhotoIcon)) {
      _dropPhoto(c);
      return true;
    }
    if (!c.group) return false;
    return update(c, icon: c.iconWas);
  }

  /// Group [c]'s photo sent again for the members the info [ver] put in: once the group's new key
  /// has reached their boards, and once no other picture is going up.
  Future<void> _photoAgain(ChatConv c, int ver) async {
    await Future<void>.delayed(photoAfterInfo);
    for (var k = 0; k < 30 && picUp != null; k++) {
      await Future<void>.delayed(const Duration(seconds: 1));
    }
    final p = _photos[c.id], name = c.photo;
    if (p == null || name == null || c.left) return;
    await _upload(c, chatPhotoMark(p, c.id, ver), photo: name, again: true);
  }

  /// This node out of group [c]: its members told, the board out of it.
  Future<bool> leave(ChatConv c) => update(c, members: [
    for (final m in c.members)
      if (m != self()) m,
  ]);

  /// Conversation [c] deleted here: its messages and their pictures, and what of yours waited
  /// for its key (never sent). The board's last few do not bring them back. The fleet's room
  /// stays, emptied; a group this node is still in stays known (its name, its members), out of
  /// the list until someone writes in it; any other is gone until a new message brings it back.
  Future<void> forget(ChatConv c) async {
    for (final m in msgs) {
      if (m.conv != c.id) continue;
      _drop(m);
      _bury(m.key);
    }
    msgs.removeWhere((m) => m.conv == c.id);
    waiting.removeWhere((m) => m.conv == c.id);
    _waitPics.removeWhere((p) => p.$1 == c.id);
    c.unread = 0;
    if (c.group && !c.left) {
      c.hidden = true;
    } else if (!c.fleet) {
      if (c.photo != null) _dropPhoto(c); // (its look goes with it, as its name)
      convs.remove(c.id);
    }
    _save();
    notifyListeners();
  }

  Future<bool> _sayInfo(ChatConv c, ChatInfo i) async {
    if (!Board.I.attached) {
      note = 'No board: a change goes out over its radio';
      notifyListeners();
      return false;
    }
    note = '';
    if (c.group) _askedAt[c.id] = wall(); // (its key comes with it: a message held now waits for that)
    final ok = await _say('chat info ${c.to} ${base64Encode(i.encode())}${_mark(c)}');
    if (!ok) {
      note = 'The board did not take it';
      notifyListeners();
    }
    return ok;
  }

  /// A name as long as a conversation's may be (48 bytes of UTF-8), cut at a character.
  String _clipName(String s) {
    var t = s.trim();
    while (utf8.encode(t).length > ChatInfo.nameMax) {
      t = String.fromCharCodes(t.runes.toList()..removeLast());
    }
    return t;
  }

  /// Conversation [id]'s thread on view, or none (null): on view, what came in is read (its
  /// disappearing timers start).
  void viewing(String? id) {
    onView = id;
    if (id == null) return;
    final c = convs[id];
    var changed = false;
    if (c != null && c.unread > 0) {
      c.unread = 0;
      changed = true;
    }
    final now = wall();
    for (final m in msgs) {
      if (m.conv == id && !m.mine && m.readAt == null) {
        m.readAt = now;
        changed = true;
      }
    }
    if (changed) {
      _armExpiry();
      _save();
      notifyListeners();
    }
  }

  /// The disappearing messages whose time has come: gone, their pictures with them.
  void _expire() {
    final now = wall();
    final gone = [
      for (final m in msgs)
        if ((m.expiresAt ?? double.infinity) <= now) m,
    ];
    if (gone.isEmpty) return;
    for (final m in gone) {
      msgs.remove(m);
      _bury(m.key); // (a board whose copy is still there says it again in its last few)
      _drop(m);
    }
    _save();
    notifyListeners();
  }

  /// A timer to the next disappearing message's time.
  void _armExpiry() {
    _expT?.cancel();
    double? next;
    for (final m in msgs) {
      final e = m.expiresAt;
      if (e != null && (next == null || e < next)) next = e;
    }
    if (next == null) return;
    final ms = ((next - wall()) * 1000).clamp(0, 7 * 24 * 3600 * 1000).round();
    _expT = Timer(Duration(milliseconds: ms + 50), () {
      _expire();
      _armExpiry();
    });
  }

  /// Runs the expiry now (tests: with [wall] moved on).
  @visibleForTesting
  void expireNow() {
    _expire();
    _armExpiry();
  }

  Future<bool> _say(String l) async {
    try {
      return await ask(l);
    } catch (_) {
      return false;
    }
  }

  Future<bool> _write(String name, Uint8List bytes) async {
    try {
      final d = await folder();
      dir = d.path;
      final f = File('${d.path}/$name');
      await f.parent.create(recursive: true);
      await f.writeAsBytes(bytes, flush: true);
      return true;
    } catch (_) {
      return false;
    }
  }

  Future<void> _delete(String name) async {
    try {
      await picFile(name)?.delete();
    } catch (_) {}
  }

  /// A message's files (its picture, its voice's clip) deleted with it.
  void _drop(ChatMsg m) {
    if (m.pic != null) unawaited(_delete(m.pic!));
    if (m.clip != null) unawaited(_delete(m.clip!));
  }

  /// An over talked in conversation [conv] (TALK: one heard there, or this device's own) as a
  /// voice message in its thread: [pcm] (16 kHz, the app's speaker's) kept as its clip (voice/...), or [secs] long with
  /// no sound of it here (the board's own microphone talked). Counted unread when heard off view,
  /// as a message is, and gone at the conversation's timer with its clip.
  Future<void> voiceIn({required String conv, required String from, required bool mine, required double t, Int16List? pcm, double secs = 0, int sess = 0}) async {
    if (conv == chatFleet) return; // (the fleet's voice is the Talk tab's)
    final c = this.conv(conv);
    final len = pcm != null && pcm.isNotEmpty ? pcm.length / talkAudioRate : secs;
    if (len <= 0) return;
    String? clip;
    if (pcm != null && pcm.isNotEmpty) {
      String two(int v) => v.toString().padLeft(2, '0');
      final at = DateTime.fromMillisecondsSinceEpoch((t * 1000).round());
      final name = 'voice/$from-${at.year}${two(at.month)}${two(at.day)}-${two(at.hour)}${two(at.minute)}${two(at.second)}-$sess-${_rng.nextInt(1 << 16)}.wav';
      if (await _write(name, talkWav(pcm, rate: talkAudioRate))) clip = name;
    }
    final mid = -1 - _rng.nextInt(0x7FFFFFFF); // its own number: never a board's (theirs are never below 0)
    _add(
      ChatMsg(from: from, to: c.dm ? (mine ? c.id : self()) : '*', mid: mid, text: '', t: t, conv: conv, mine: mine, timer: c.timer, voice: len, clip: clip, sealed: true),
      old: false,
    );
  }

  void _save() {
    _saveT?.cancel();
    _saveT = Timer(const Duration(milliseconds: 400), () => _saving = _keep(_saving));
  }

  Future<void>? _saving; // the last save begun: done once it and every one before it are on disk

  /// The chat written to its file once [before] (the save begun before it) is: one write at a
  /// time, the newest last, never an older one landing over it.
  Future<void> _keep(Future<void>? before) async {
    await before;
    try {
      final d = await folder();
      await d.create(recursive: true);
      await writeWhole(
        File('${d.path}/chat.json'),
        jsonEncode({
          'v': 2,
          'convs': [for (final c in convs.values) c.toJson()],
          'msgs': [for (final m in msgs) m.toJson()],
          if (waiting.isNotEmpty) 'waiting': [for (final m in waiting) m.toJson()],
          if (_gone.isNotEmpty) 'gone': _gone.toList(),
          if (keysOn != null)
            'keys': {
              'on': keysOn,
              if (myFp != null) 'me': myFp,
              'kept': myKept,
              'peers': {for (final e in keys.entries) e.key: e.value.toJson()},
              'groups': gkeys,
            },
        }),
      );
    } catch (_) {}
  }

  /// The last save begun, once it is on disk: a test's restart waits for it after the save's
  /// timer, since a busy machine (the whole suite at once) can take longer to write it than any
  /// fixed wait allows.
  @visibleForTesting
  Future<void> saved() => _saving ?? Future<void>.value();

  /// Nothing held (a test's teardown).
  @visibleForTesting
  void resetForTest() {
    _silentT?.cancel();
    _saveT?.cancel();
    _expT?.cancel();
    _silentT = _saveT = _expT = null;
    msgs.clear();
    _keys.clear();
    _gone.clear();
    convs
      ..clear()
      ..[chatFleet] = ChatConv(chatFleet);
    _pics.clear();
    _myPics.clear();
    _myPhotos.clear();
    _photos.clear();
    onView = null;
    note = '';
    supported = null;
    onNew = null;
    picUp = null;
    _wait = null;
    _waitFor = null;
    _loaded = false;
    keysOn = null;
    myFp = null;
    myKept = true;
    keys.clear();
    gkeys.clear();
    gpq.clear();
    oldFw.clear();
    waiting.clear();
    _waitPics.clear();
    _listing = null;
    _keysAsked = false;
    _askedAt.clear();
  }
}
