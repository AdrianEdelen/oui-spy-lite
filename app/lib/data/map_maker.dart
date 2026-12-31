// Makes a map of an area (map_area.dart): for the app's own map with no internet, for the MAP screen of a
// Recon, or for both. Its tiles are got from the imagery's own server, each made ready for a Recon
// (recon_tile.dart), and put on the Recon's microSD card as a map file, or a few (tile_pack.dart).
//
// The tiles are put together on this machine (saved_maps.dart): one file of pictures, one after another in
// the map file's own order, and beside it what each one is, 16 bytes a tile. A map for the app stays there,
// and shows from its first tile; one for a card only goes once it is on it. So it can stop at any time
// (STOP, the app closed, the internet gone, the card pulled) and go on from the last tile it has, nothing
// of a map is held in memory, and a card is only written from start to end, in one go, each map file in a
// piece: the Recon reads a file that lies in pieces all over the card slowly.
//
// Gentle with the server: four tiles at a time over connections kept open, as one person's map viewer
// asks; it waits when told to; and nothing is asked for where the two zooms over it had no picture
// (the sea off a coast: of 516 such tiles tried along sixteen US coasts and borders, none had one).
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:http/http.dart' as http;

import 'desk.dart' show deskBuild, deskMac, theMachine, thisMachine;
import 'desk_keep.dart';
import 'map_area.dart';
import 'recon_tile.dart';
import 'saved_maps.dart';
import 'sd_card.dart';
import 'steady.dart';
import 'tile_pack.dart';
import 'tiles.dart' show layerById, tileHeaders;
import 'whole_file.dart';

enum MakerStage {
  /// No map under way.
  none,

  /// Getting its tiles.
  getting,

  /// Writing it onto the card.
  writing,

  /// Stopped part of the way, by hand or by something in the way ([MapMaker.problem]).
  stopped,

  /// Where it was to go; its tiles still here, for another card.
  done,
}

/// Something that stopped the map, said so it can be put right.
class _Problem implements Exception {
  const _Problem(this.say);
  final String say;
}

/// Stopped by hand.
class _Halted implements Exception {
  const _Halted();
}

/// What asking for a tile once came to: no picture there; one the Recon draws as it is; one to be made
/// ready; the server wants to be left alone a while; no answer, or not a picture.
enum _Got { none, ready, make, busy, failed }

/// What is on the card under a name that a file of the map would have: nothing; another map; this one,
/// but spoilt; this one, whole.
enum _There { nothing, other, spoilt, whole }

class MapMaker extends ChangeNotifier {
  MapMaker({http.Client Function()? client, SavedMaps? maps, Future<int?> Function(String path)? room, void Function(bool on)? keep, this.packBytes = packMax, this.second = const Duration(seconds: 1)})
    : _newClient = client ?? http.Client.new,
      _given = maps,
      _room = room ?? ownFree,
      _keep = keep ?? ((on) => deskBuild ? DeskKeep.I.making(on) : unawaited(AndroidCards.awake(on)));

  static MapMaker I = MapMaker();

  final http.Client Function() _newClient;
  final SavedMaps? _given;
  final Future<int?> Function(String path) _room;

  /// Where the maps are kept.
  SavedMaps get maps => _given ?? SavedMaps.I;
  final void Function(bool on) _keep;

  /// The most bytes in one map file, and how long a second is when it waits (the tests have small ones).
  final int packBytes;
  final Duration second;

  /// Tiles asked for at once, the tries a tile gets, and how long one may take.
  static const atOnce = 4, tries = 5, patience = Duration(seconds: 20);

  MakerStage stage = MakerStage.none;
  MapJob? job;

  /// What stopped it, in plain words; '' when it was stopped by hand, or runs.
  String problem = '';

  /// The card that stopped it, and how, when a card did; and the room the map takes on it, when that is
  /// what it did not have.
  (CardInfo, CardFail)? fault;
  int needs = 0;

  /// The server does not answer now: it is asked again until it does.
  bool waiting = false;

  /// The card being written, or written last, and the map files put on it.
  CardInfo? card;
  List<CardEntry> onCard = const [];

  /// The one under way, with its tiles.
  SavedMap? _map;
  TileStore? get _store => _map?.store;
  bool _halt = false;
  http.Client? _client;
  Future<void>? _run;

  bool get running => stage == MakerStage.getting || stage == MakerStage.writing;

  /// At work, though not yet on the map itself: the card is looked at first.
  bool get busy => _run != null;

  /// The last map made here, for the next one to start from.
  MapJob? last;

  // ---------------------------------------------------------------- how it goes

  /// Tiles settled, and how many there are.
  int get settled => _store?.settled ?? 0;
  int get total => job?.plan.tiles ?? 0;

  /// The map's size so far, on this machine.
  int get bytes => _store?.bytes ?? 0;

  int _wrote = 0, _toWrite = 0;

  /// All its tiles are here: only the card is left.
  bool get allHere => total > 0 && settled >= total;

  /// How far the stage is, 0 to 1.
  double get progress => switch (stage) {
    MakerStage.none => 0,
    MakerStage.writing => _toWrite == 0 ? 0 : _wrote / _toWrite,
    MakerStage.done => 1,
    _ => total == 0 ? 0 : (settled / total).clamp(0.0, 1.0),
  };

  int get wrote => _wrote;
  int get toWrite => _toWrite;

  // how it went over the last half minute: (when, how far)
  final _pace = <(DateTime, double)>[];

  void _mark(double at) {
    final now = timeNow();
    if (_pace.isNotEmpty && now.difference(_pace.last.$1) < const Duration(seconds: 1)) return;
    _pace.add((now, at));
    while (_pace.length > 2 && now.difference(_pace.first.$1) > const Duration(seconds: 30)) {
      _pace.removeAt(0);
    }
  }

  /// Tiles, or the card's bytes, a second; 0 until it is known.
  double get speed {
    if (_pace.length < 2) return 0;
    final s = _pace.last.$1.difference(_pace.first.$1).inMilliseconds / 1000;
    return s <= 0 ? 0 : math.max(0, (_pace.last.$2 - _pace.first.$2) / s);
  }

  /// The seconds left, as it has been going; null until that is known.
  double? get secondsLeft {
    final v = speed;
    if (_pace.length < 4 || v <= 0) return null;
    if (stage == MakerStage.writing) return (_toWrite - _wrote) / v;
    if (stage != MakerStage.getting) return null;
    final per = settled == 0 ? 25000.0 : bytes / settled;
    return (total - settled) / v + total * per / cardBytesPerS;
  }

  DateTime _told = DateTime(0);

  // a few times a second at most, and at once when [now]
  void _tell({bool now = false}) {
    final t = timeNow();
    if (!now && t.difference(_told) < const Duration(milliseconds: 250)) return;
    _told = t;
    notifyListeners();
  }

  // ------------------------------------------------------------- what is asked of it

  bool _loaded = false;

  /// The map that was under way when the app was closed, once. One that was done is let go.
  Future<void> load() async {
    if (_loaded || busy) return;
    _loaded = true;
    try {
      await maps.load();
      final f = File('${(await maps.home()).path}/last.json');
      if (!await f.exists()) return;
      final said = jsonDecode(await f.readAsString()) as Map<String, dynamic>;
      last = MapJob.fromJson(said);
      final m = maps.all.where((m) => m.id == said['now']).firstOrNull;
      if (m == null || busy) return;
      if (m.done) return await _drop(m);
      await m.look();
      if (!busy) _take(m);
    } catch (e) {
      debugPrint('map maker: $e');
    }
  }

  /// [m] again: to go on with where it stopped, or, when all of it is here, for a card. Not while another
  /// is at work.
  Future<void> open(SavedMap m) async {
    if (busy || identical(m, _map)) return;
    await _letGo();
    await m.look();
    if (busy) return;
    if (m.whole) m.job.card = true;
    _take(m);
  }

  // [m] is the one under way, and stopped.
  void _take(SavedMap m) {
    _map = m;
    job = m.job;
    card = m.folder.isEmpty ? null : CardInfo(m.folder, m.folder.split('/').last, format: CardFormat.other, formatName: '', folder: true);
    stage = MakerStage.stopped;
    _tell(now: true);
  }

  static const noCard = 'Put the card in, to write to.';

  /// Why [plan] cannot be made for [c] as it is, in plain words; null when it can. [keep]: it is for the
  /// app's own map too, and needs no card.
  static String? whyNot(TilePlan plan, CardInfo? c, {bool keep = false}) {
    if (!plan.imagery.has(plan.area)) return 'No pictures to keep of this area. They cover ${plan.imagery.coversText}.';
    if (plan.tiles > plan.imagery.maxTiles) return 'Too much for one map: move in closer, or go less close in.';
    if (c == null) return keep ? null : noCard;
    if (cardTrouble(c) case final t?) return t;
    if (c.free != null && c.free! < plan.bytes) return 'The map needs about ${sizeText(plan.bytes)} and ${c.folder ? 'this folder' : 'the card'} has ${sizeText(c.free!)} free: a smaller area, or less close in.';
    return null;
  }

  /// What keeps a Recon from using card [c], in plain words, and what to do; null: nothing.
  static String? cardTrouble(CardInfo c) {
    if (c.locked && !c.folder) return 'This card is locked. Slide the little switch on its adapter the other way, and put it back in.';
    if (c.closed && c.format == CardFormat.fat && !c.gpt) return 'The card is in, but this computer has not opened it: open it in your file manager.';
    if (!c.folder && (c.gpt || c.format == CardFormat.exfat || c.format == CardFormat.other)) {
      final what = c.format == CardFormat.fat
          ? 'This card is FAT32, but erased with a GUID map, which a Recon cannot read.'
          : 'This card is ${c.formatName.isEmpty ? 'not FAT32' : c.formatName}, and a Recon reads FAT32 only.';
      return c.whole.isEmpty ? '$what To put that right, which wipes the card: $byHand' : '$what Format it first.';
    }
    if (!c.readOnly) return null;
    if (c.folder) return 'Nothing can be written to this folder: choose another.';
    final what = _start('$theMachine opened this card for reading only.');
    return c.whole.isEmpty ? '$what To put that right, which wipes the card: $byHand' : '$what Format it first.';
  }

  /// How to make a card one that a Recon reads by hand, where the app is now: it cannot, or could not. A
  /// Mac's Disk Utility picks the GUID map by itself, so the older one is named.
  static String get byHand => !deskBuild
      ? 'format it in a Recon (SETTINGS, MAPS, FORMAT CARD), or as FAT32 on a computer.'
      : deskMac
      ? 'in Disk Utility, choose View, Show All Devices. Pick the card reader itself, the line over the card\'s name. Press Erase, with the format MS-DOS (FAT32) and the scheme Master Boot Record.'
      : 'in Disks, pick the card. Choose Format Disk, with the partitioning Compatible with all systems (MBR / DOS). Then press + to add a partition, and pick the type For use with all systems and devices (FAT).';

  /// Makes [j], and writes it to [to] when it is for a card. What stands in the way is found first, not
  /// after an hour, and before the map before is let go.
  Future<void> start(MapJob j, CardInfo? to) => _go(to, () async {
    if (to != null) {
      final disk = CardReader.I.open(to);
      await disk.ready();
      if (!to.folder) {
        final n = _packsIn(await disk.list()).length;
        if (n >= packsRead) throw _Problem('This card has $n map files, and a Recon reads $packsRead at most. Take some off it first (they are in its maps folder).');
      }
    }
    final home = await maps.home();
    await home.create(recursive: true);
    final free = await _room(home.path), need = j.plan.bytes * 11 ~/ 10 + 100000000;
    if (free != null && free + (_goes(_map) ? bytes : 0) < need) {
      throw _Problem('${j.keep ? 'The map needs' : 'The map is put together on $thisMachine first, which needs'} about ${sizeText(need)} free ${j.keep ? 'on $thisMachine' : 'here'}: there is ${sizeText(free)}.');
    }
    await _letGo();
    job = last = j..card = to != null;
    card = to;
    stage = MakerStage.getting;
    _tell(now: true);
    _map = await maps.make(j);
    await _map!.open();
    await _save();
    await _getAndWrite(to);
  });

  /// Goes on from where it stopped, onto [to] when it is for a card (null: the card comes later).
  Future<void> carryOn(CardInfo? to) => _go(to, () async {
    final j = job;
    if (j == null) return;
    stage = MakerStage.getting;
    if (to != null) {
      card = to;
      j.card = true;
    }
    _tell(now: true);
    final m = _map ??= await maps.make(j);
    m.done = false;
    await m.open();
    await _save();
    await _getAndWrite(to);
  });

  /// Writes the map that is done onto another card.
  Future<void> writeTo(CardInfo to) => carryOn(to);

  /// Where the map that is stopped is to go from here on.
  Future<void> want({bool? keep, bool? card}) async {
    final j = job;
    if (j == null || busy) return;
    j.keep = keep ?? j.keep;
    j.card = card ?? j.card;
    final m = _map;
    if (m != null) m.done = allHere && j.keep && !j.card;
    if (m?.done == true) {
      stage = MakerStage.done;
      problem = '';
      fault = null;
    }
    _tell(now: true);
    maps.changed();
    await m?.save();
  }

  /// Stops where it is; [carryOn] goes on from there.
  Future<void> stop() async {
    if (_run == null) return;
    _halt = true;
    _client?.close(); // what is on its way is let go
    await _run;
  }

  /// The map let go: it stays on this machine, but for one that is on its card and was for that only.
  Future<void> clear() async {
    await stop();
    await _letGo();
    _tell(now: true);
  }

  /// [m] gone from this machine, its tiles with it. What is on a card stays there.
  Future<void> remove(SavedMap m) async {
    if (identical(m, _map)) await clear();
    if (maps.all.contains(m)) await maps.remove(m);
  }

  /// Its page was closed: a map that is where it was to go is done with.
  void pageClosed() {
    if (!busy && (stage == MakerStage.done || _map?.done == true)) unawaited(clear());
  }

  /// Done, and only for a card: it takes no more room here once it is let go.
  static bool _goes(SavedMap? m) => m != null && m.done && !m.job.keep;

  Future<void> _letGo() async {
    final m = _map;
    _map = null;
    job = null;
    stage = MakerStage.none;
    problem = '';
    fault = null;
    onCard = const [];
    _wrote = _toWrite = 0;
    _loaded = true;
    if (m != null) await _drop(m);
  }

  Future<void> _drop(SavedMap m) async {
    await m.close();
    if (_goes(m)) await maps.remove(m);
  }

  // What it is and how far, for when the app is opened again; and as the next one's start.
  Future<void> _save() async {
    final m = _map!;
    m.folder = m.job.card && card?.folder == true ? card!.id : '';
    await m.save();
    await writeWhole(File('${(await maps.home()).path}/last.json'), jsonEncode({...m.job.toJson(), 'now': m.id}));
  }

  // One run at a time; however it ends, the stage says how.
  Future<void> _go(CardInfo? to, Future<void> Function() body) async {
    if (_run != null) return;
    final over = Completer<void>();
    _run = over.future;
    _halt = false;
    problem = '';
    fault = null;
    needs = 0;
    waiting = false;
    _pace.clear();
    _keep(true);
    _tell(now: true);
    try {
      await body();
    } on _Halted {
      _fell('');
    } on _Problem catch (e) {
      _fell(e.say);
    } on CardError catch (e) {
      _fell(_cardSays(e, to));
      if (to != null) fault = (to, e.why);
    } on FileSystemException catch (e) {
      final full = e.osError?.errorCode == 28;
      _fell(full ? _start('$thisMachine is full. Make some room on it, then carry on.') : 'Could not keep the map on $thisMachine: ${e.osError?.message ?? e.message}.');
    } catch (e) {
      _fell('Something went wrong: $e');
    }
    try {
      await _store?.close();
    } catch (_) {}
    waiting = false;
    _keep(false);
    _run = null;
    over.complete();
    _tell(now: true);
  }

  // (found before it began: what was there before is as it was)
  void _fell(String say) {
    problem = say;
    if (running) stage = MakerStage.stopped;
  }

  static String _start(String s) => s[0].toUpperCase() + s.substring(1);

  String _cardSays(CardError e, CardInfo? to) {
    final what = to?.folder == true ? 'folder' : 'card';
    final here = !running
        ? ''
        : allHere
        ? ' The map is on $thisMachine, ready to write.'
        : '';
    return switch (e.why) {
      CardFail.full => 'The $what is full. Make room on it, or use another.$here',
      CardFail.gone => to?.folder == true ? 'The folder is not there any more. Choose another.$here' : 'The card is not there. Put it back in.$here',
      CardFail.locked => 'The card is locked. Slide the little switch on its adapter the other way, and put it back in.$here',
      CardFail.denied when deskMac => 'The Mac does not let the app write there. In System Settings, Privacy & Security, Files and Folders, switch on Removable Volumes for OUI SPY.$here',
      CardFail.denied => _start('$theMachine does not let the app write there.$here'),
      CardFail.busy => 'Something on $thisMachine has the $what open. Close that, and try again.$here',
      CardFail.other => 'The $what gave an error${e.said.isEmpty ? '' : ' (${e.said})'}. Try it again, or another card.$here',
    };
  }

  Future<void> _getAndWrite(CardInfo? to) async {
    if (!allHere) {
      await _get();
      await _store!.flush();
      await _save();
    }
    if (to != null) {
      await _write(to);
    } else if (job!.card) {
      throw _Problem('The map is on $thisMachine, ready to write. Put the card in.');
    }
    _map!.done = true;
    await _save();
    stage = MakerStage.done;
    maps.changed();
  }

  // ------------------------------------------------------------- getting the tiles

  // Settled but not yet in the files, as an earlier one is still on its way: by place.
  final _held = <int, Uint8List?>{};
  int _heldBytes = 0;

  // by place: 0 not known, 1 no picture there, 2 a picture
  Uint8List _known = Uint8List(0);
  static const _none = 1, _some = 2;

  DateTime _answered = DateTime(0); // when the server last gave a tile, or said there is none
  DateTime _calm = DateTime(0); // it asked to be left alone until then

  Future<void> _get() async {
    final s = _store!, plan = job!.plan;
    _held.clear();
    _heldBytes = 0;
    _known = Uint8List(plan.length);
    for (var p = 0; p < s.next; p++) {
      final (z, x, y) = plan.tile(p);
      if (plan.covered(z, x, y)) _known[p] = s.has(p) ? _some : _none;
    }
    _settledTo = s.next;
    _answered = timeNow();
    _calm = DateTime(0);
    var next = s.next;
    final client = _client = _newClient();

    // the next tile to ask for, past those there is no use asking for
    int? take() {
      while (next < plan.length) {
        final p = next++;
        final (z, x, y) = plan.tile(p);
        if (!plan.covered(z, x, y)) continue;
        if (!_hopeless(plan, z, x, y)) return p;
        _known[p] = _none;
        _held[p] = null;
      }
      return null;
    }

    Object? fell;
    StackTrace? where;
    Future<void> worker() async {
      try {
        while (!_halt && fell == null) {
          // one tile that will not come holds the others back once they are this many
          while (_heldBytes > 16000000 && !_halt && fell == null) {
            await Future<void>.delayed(const Duration(milliseconds: 50));
          }
          final p = take();
          if (p == null) break;
          final b = await _tile(client, plan, p);
          _known[p] = b == null ? _none : _some;
          _held[p] = b;
          _heldBytes += b?.length ?? 0;
          await _settle();
        }
      } catch (e, t) {
        fell ??= e;
        where ??= t;
      }
    }

    try {
      await Future.wait([for (var i = 0; i < atOnce; i++) worker()]);
      if (fell == null && !_halt) await _settle(); // a run of nothing at the end
    } finally {
      client.close();
      _client = null;
      _held.clear();
      _heldBytes = 0;
    }
    if (fell != null && fell is! _Halted) Error.throwWithStackTrace(fell!, where!);
    if (_halt) throw const _Halted();
  }

  /// No picture in the two zooms over it: none here. One zoom alone does not say so: Hawaii and Puerto
  /// Rico have a zoom with nothing in it, and pictures closer in.
  bool _hopeless(TilePlan plan, int z, int x, int y) {
    if (z < 11) return false;
    final a = plan.placeOf(z - 1, x >> 1, y >> 1), b = plan.placeOf(z - 2, x >> 2, y >> 2);
    return a >= 0 && b >= 0 && _known[a] == _none && _known[b] == _none;
  }

  int _settledTo = 0; // every place before it is in the files, or out of the imagery's reach
  bool _settling = false, _more = false;

  // What is held, into the files, as far as it goes without a gap.
  Future<void> _settle() async {
    _more = true;
    if (_settling) return;
    _settling = true;
    final s = _store!, plan = job!.plan;
    try {
      while (_more) {
        _more = false;
        final out = <(int, Uint8List?)>[];
        while (_settledTo < plan.length && out.length < 512) {
          final (z, x, y) = plan.tile(_settledTo);
          if (plan.covered(z, x, y)) {
            if (!_held.containsKey(_settledTo)) break;
            final b = _held.remove(_settledTo);
            _heldBytes -= b?.length ?? 0;
            out.add((_settledTo, b));
          }
          _settledTo++;
        }
        if (out.isEmpty) break;
        await s.add(out);
        _more = true;
        _mark(s.settled.toDouble());
        _tell();
      }
    } finally {
      _settling = false;
    }
  }

  /// [n] seconds gone by, or stopped before.
  Future<void> _rest(int n) async {
    final until = timeNow().add(second * n);
    while (!_halt) {
      final d = until.difference(timeNow());
      if (d <= Duration.zero) return;
      await Future<void>.delayed(d < const Duration(milliseconds: 200) ? d : const Duration(milliseconds: 200));
    }
    throw const _Halted();
  }

  /// The tile at [place], ready for the Recon; null when there is no picture there. Asked for until it
  /// comes: for as long as it takes while the server is away, but [tries] times and once more when it is
  /// there and gives others; then this one is let go.
  Future<Uint8List?> _tile(http.Client client, TilePlan plan, int place) async {
    final (z, x, y) = plan.tile(place);
    final url = Uri.parse(layerById(plan.imagery.layer).tile(z, x, y));
    var fails = 0, there = 0;
    while (true) {
      while (_calm.isAfter(timeNow())) {
        await _rest(1);
      }
      if (_halt) throw const _Halted();
      final (how, b) = await _ask(client, url);
      if (_halt) throw const _Halted();
      switch (how) {
        case _Got.none:
          return null;
        case _Got.ready:
          return b;
        case _Got.make:
          try {
            return await _make(plan, z, x, y, b!);
          } on FormatException catch (_) {
            fails++; // a picture that cannot be read: asked for again
          }
        case _Got.busy:
          continue;
        case _Got.failed:
          fails++;
      }
      if (!waiting && fails > 1 && timeNow().difference(_answered) > second * 10) {
        waiting = true;
        _tell(now: true);
      }
      // it is the server's doing only if the server is there, asked now: others may have come since this
      // one was first asked for, and the internet gone right after
      if (fails >= tries && await _alive(client, plan) && ++there == 2) {
        job!.missed++;
        return null;
      }
      await _rest(math.min(30, 1 << math.min(fails - 1, 5)));
    }
  }

  // Asks for a tile once.
  Future<(_Got, Uint8List?)> _ask(http.Client client, Uri url) async {
    try {
      final r = await client.get(url, headers: tileHeaders).timeout(patience);
      if (r.statusCode == 429 || r.statusCode == 503) {
        final s = int.tryParse(r.headers['retry-after'] ?? '') ?? 10;
        _calm = timeNow().add(second * s.clamp(1, 120));
        return (_Got.busy, null);
      }
      final look = r.statusCode == 200 ? lookAt(r.bodyBytes) : TileBody.junk;
      final none = r.statusCode == 404 || r.statusCode == 204;
      if (!none && look == TileBody.junk) return (_Got.failed, null);
      _answered = timeNow();
      if (waiting) {
        waiting = false;
        _pace.clear();
        _tell(now: true);
      }
      return none ? (_Got.none, null) : (look == TileBody.ready ? _Got.ready : _Got.make, r.bodyBytes);
    } catch (_) {
      return (_Got.failed, null); // no internet, or cut off, or too slow
    }
  }

  // The whole world's one tile: there whenever the server is. A server that turns the app away is not
  // waited for.
  Future<bool> _alive(http.Client client, TilePlan plan) async {
    final http.Response r;
    try {
      r = await client.get(Uri.parse(layerById(plan.imagery.layer).tile(0, 0, 0)), headers: tileHeaders).timeout(patience);
    } catch (_) {
      return false;
    }
    if (r.statusCode == 401 || r.statusCode == 403) throw const _Problem('The map server turned the app away. Try again later, or look for a newer version of the app.');
    return r.statusCode == 200 && isJpeg(r.bodyBytes);
  }

  final _flat = <int>{}; // the small pictures that had nothing in them: the server sends the same few

  Future<Uint8List?> _make(TilePlan plan, int z, int x, int y, Uint8List body) async {
    final id = body.length > 4096 ? 0 : Object.hash(body.length, Object.hashAll(body));
    if (id != 0 && _flat.contains(id)) return null;
    // a PNG may be see-through: the nearest tile further out that has a picture goes under it
    Uint8List? under;
    var up = 1;
    if (isPng(body)) {
      for (; up <= 6 && z - up >= 0; up++) {
        final p = plan.placeOf(z - up, x >> up, y >> up);
        if (p < 0 || _known[p] != _some) continue;
        under = _held[p] ?? await _store!.picture(p);
        if (under != null) break;
      }
    }
    final out = await compute(makeTile, TileWork(body, under: under, up: up, ux: x, uy: y));
    if (out == null && id != 0 && _flat.length < 1000) _flat.add(id);
    return out;
  }

  // ------------------------------------------------------------ writing the card

  static Iterable<CardEntry> _packsIn(List<CardEntry> l) => l.where((e) => e.name.toLowerCase().endsWith('.pak') && !e.name.startsWith('._'));

  Future<void> _write(CardInfo to) async {
    final s = _store!, j = job!;
    card = to;
    stage = MakerStage.writing;
    _wrote = _toWrite = 0;
    _pace.clear();
    _tell(now: true);
    final cuts = s.tiles().cuts(max: packBytes);
    if (cuts.isEmpty) throw const _Problem('The server had no picture of this area.');
    final disk = CardReader.I.open(to);
    await disk.ready();
    final there = await disk.list();
    final (base, look) = await _base(disk, there, fileBase(j.name), cuts, s.pictures);
    if (base != j.file) {
      j.file = base;
      await _save();
    }
    final names = _names(base, cuts.length);
    final spoilt = [for (final (i, how) in look.indexed) if (how == _There.spoilt) names[i]];
    for (final n in spoilt) {
      await disk.delete(n);
    }
    final done = [for (final how in look) how == _There.whole];
    final fresh = done.where((d) => !d).length, packs = _packsIn(there).length - spoilt.length;
    if (!to.folder && packs + fresh > packsRead) {
      throw _Problem('This card has $packs map files, and a Recon reads $packsRead at most. Take some off it first (they are in its maps folder).');
    }
    // (a little over: the card gives a file whole blocks)
    final need = [for (final (i, c) in cuts.indexed) if (!done[i]) c.size + 1000000].fold(0, (a, b) => a + b);
    final free = await disk.free();
    if (free != null && free < need) {
      fault = (to, CardFail.full);
      needs = need;
      throw _Problem('The map is ${sizeText(need)} and ${to.folder ? 'this folder' : 'the card'} has ${sizeText(free)} free. Make room on it, or use another. The map is on $thisMachine, ready to write.');
    }
    _toWrite = [for (final (i, c) in cuts.indexed) if (!done[i]) c.size].fold(0, (a, b) => a + b);
    for (final (i, c) in cuts.indexed) {
      if (!done[i]) await _writePack(disk, names[i], c, s.pictures.path);
    }
    onCard = [for (final (i, c) in cuts.indexed) CardEntry(names[i], c.size)];
  }

  static List<String> _names(String base, int n) => [for (var i = 1; i <= n; i++) n == 1 ? '$base.pak' : '$base-part$i.pak'];

  // The map's name on the card: one no other map there has. This same map there already, or part of it,
  // keeps its name, and what is there and whole is left as it is. With it, what each file finds there.
  Future<(String, List<_There>)> _base(CardDisk disk, List<CardEntry> there, String want, List<PackCut> cuts, File pictures) async {
    for (var n = 1; ; n++) {
      final base = n == 1 ? want : '$want-$n', names = _names(base, cuts.length);
      final taken = there.map((e) => e.name.toLowerCase()).any((e) => !names.contains(e) && (e == '$base.pak' || (e.startsWith('$base-part') && e.endsWith('.pak'))));
      if (taken) continue;
      final look = [for (final (i, c) in cuts.indexed) await _look(disk, there, names[i], c, pictures)];
      if (!look.contains(_There.other)) return (base, look);
    }
  }

  // The file [name] on the card next to [c]: this map by its size and its first bytes, and whole by all
  // of its list and a few pieces of the pictures, from the first to the last.
  Future<_There> _look(CardDisk disk, List<CardEntry> there, String name, PackCut c, File pictures) async {
    final e = there.where((e) => e.name.toLowerCase() == name).firstOrNull;
    if (e == null) return _There.nothing;
    if (e.size != c.size || !listEquals(await disk.read(e.name, 0, packHead), c.head())) return _There.other;
    var at = packHead;
    for (final b in c.index()) {
      if (!listEquals(await disk.read(e.name, at, b.length), b)) return _There.spoilt;
      at += b.length;
    }
    const pieces = 16, long = 4096;
    final mine = await pictures.open();
    try {
      for (var i = 0; i < pieces; i++) {
        final from = math.max(0, c.bytes - long) * i ~/ (pieces - 1);
        await mine.setPosition(c.dataFrom + from);
        if (!listEquals(await disk.read(e.name, at + from, long), await mine.read(math.min(long, c.bytes - from)))) return _There.spoilt;
      }
    } finally {
      await mine.close();
    }
    return _There.whole;
  }

  static const _piece = 1 << 20, _flushEvery = 32 << 20;

  // One map file: under another name until all of it is on the card, so a Recon never meets half a map.
  Future<void> _writePack(CardDisk disk, String name, PackCut c, String pictures) async {
    const tmp = 'ouispy.tmp';
    final f = await disk.create(tmp);
    var open = true;
    try {
      var loose = 0;
      Future<void> step(int n) async {
        _wrote += n;
        loose += n;
        if (loose >= _flushEvery) {
          loose = 0;
          await f.flush(); // what is counted as written is on the card, not waiting for it
        }
        _mark(_wrote.toDouble());
        _tell();
        if (_halt) throw const _Halted();
      }

      final head = c.head();
      await f.write(head);
      await step(head.length);
      for (final b in c.index()) {
        await f.write(b);
        await step(b.length);
      }
      for (var at = 0; at < c.bytes; at += _piece) {
        final n = math.min(_piece, c.bytes - at);
        await f.copy(pictures, c.dataFrom + at, n);
        await step(n);
      }
      await f.flush();
      open = false;
      await f.close();
      await disk.rename(tmp, name);
      final e = (await disk.list()).where((e) => e.name.toLowerCase() == name).firstOrNull;
      if (e == null || e.size != c.size) throw const CardError(CardFail.other, 'the map file is not there whole');
    } catch (_) {
      // what was written of it goes, as far as the card still lets it
      try {
        if (open) await f.close();
      } catch (_) {}
      try {
        await disk.delete(tmp);
      } catch (_) {}
      rethrow;
    }
  }
}
