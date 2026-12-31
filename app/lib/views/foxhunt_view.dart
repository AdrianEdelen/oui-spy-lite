// FOXHUNT: pick one device and walk it down. The target comes from what the fleet's detectors
// caught, from wardrive sightings (Wi-Fi APs, Bluetooth, and whatever bands a later build
// adds), from the devices heard probing (Probes: the wardrive's live probe requests, each
// device once at its newest, every one of them), or a typed MAC. The hunt itself is FIND IT
// (proximity_view.dart): the Recon's own foxhunter signal when a Recon is hunting that device,
// else the strongest mesh node's.
//
// One hunt at a time, and a row is always its own device: a row's tap opens FIND IT on that
// device; its HUNT (the raccoon at its end: row_hunt.dart) hunts it, by its MAC, and opens the
// foxhunt map on it ([startDeviceHunt]); HUNTING marks the one row whose MAC the board hunts.
// The Devices page's other lists have no HUNT: a device there breaks out into its hunt from its
// own page (device_detail.dart). Hunting whatever device probes for a network (a probe hunt,
// probe_hunt.dart) has its own entry, ANY DEVICE PROBING FOR A NETWORK (a network heard asked
// for, the most recent first, or one typed by hand), which says HUNTING ANY DEVICE PROBING FOR
// <name> while it runs, with STOP; no device row is marked then. A row's pencil names its device
// (as its page does: common.dart askRenameDevice). A long press on a row (a right-click on a
// computer) deletes its device from the hunt's lists, or every device in that list
// (hunt_delete.dart): nothing destroyed, a device heard again listed again, the tabs' counts
// following at once.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../data/blue_modes.dart';
import '../data/det_kinds.dart' show isSensed;
import '../data/fox_meter.dart' show foxAgeText;
import '../data/hunt_deletes.dart';
import '../data/lookup.dart';
import '../data/mesh_sensors.dart' show senseNodeOf;
import '../data/model.dart' show Det;
import '../data/probe_intel.dart' show makerOf;
import '../data/probes.dart';
import '../data/steady.dart';
import '../data/wardrive.dart';
import '../main.dart';
import '../theme.dart';
import 'search_view.dart';
import 'common.dart';
import 'fox_app_hunt.dart' show FoxAppHunt;
import 'fox_hunt_map.dart' show FoxHuntMapPage, openFoxHuntMap;
import 'hunt_delete.dart';
import 'hunt_stop.dart';
import 'probe_hunt.dart';
import 'probes_live_view.dart' show HeardRow, probesLiveWhere;
import 'probes_view.dart' show probeKnown;
import 'row_hunt.dart' show RowHunt;
import 'shown.dart';

/// HUNT on a device's row in the foxhunt area (row_hunt.dart), and its page's HUNT IT
/// (device_detail.dart): that device, and only it, hunted by its MAC (`fox target <mac>`), at once
/// and never asked (hunt_stop.dart huntStart): the board on this phone switched to Foxhunter
/// whatever mode ran, and a hunt it runs now gives way (the board holds one target); a toast says
/// what happened. Then the foxhunt map on it (fox_hunt_map.dart), over the page it was started
/// from: back goes to that. Already its target: the foxhunt map at once. With no board that hunts
/// (nothing on the link, or a board without Foxhunter) the same map, the app hunting it itself
/// (fox_app_hunt.dart: what the phone and its mesh hear of it, its walk from the phone's GPS).
Future<void> startDeviceHunt(BuildContext context, String mac, {String title = ''}) async {
  final target = normMac(mac);
  if (target == null) return;
  // someone a mesh sensor caught has no radio to hunt: their sensor's page, where they are
  if (senseNodeOf(target) != null) {
    openDevice(context, target);
    return;
  }
  final b = Board.I;
  if (!b.unified) {
    final a = FoxAppHunt.I;
    if (a.mac != target || !a.running) a.start(target);
    unawaited(Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => FoxHuntMapPage(mac: target, title: title, hunt: a))));
    return;
  }
  if (!reconHunts(target)) {
    await huntStart(b, huntWho(target), () => b.foxHunt(target));
    if (!context.mounted) return;
  }
  unawaited(Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => FoxHuntMapPage(mac: target, title: title))));
}

/// "AA:BB:CC:DD:EE:FF", or null when it is not a MAC.
String? normMac(String s) {
  final h = s.toUpperCase().replaceAll(RegExp(r'[^0-9A-F]'), '');
  if (h.length != 12 || s.toUpperCase().replaceAll(RegExp(r'[0-9A-F:\-\s]'), '').isNotEmpty) return null;
  return [for (var i = 0; i < 12; i += 2) h.substring(i, i + 2)].join(':');
}

class FoxhuntView extends StatefulWidget {
  const FoxhuntView({super.key, this.probes});

  /// The probe database whose networks Any device probing for a network offers: the app's own
  /// ([Probes.I]) unless a test gives one.
  final Probes? probes;
  @override
  State<FoxhuntView> createState() => _FoxhuntViewState();
}

class _FoxhuntViewState extends State<FoxhuntView> with SharedSearch {
  String get q => sq; // the shared search bar
  int src = 0; // 0 detections, 1 wardrive, 2 probes
  bool live = true; // Detections: Live (heard in the last 5 min) or History (everything)
  final holdDet = ScrollHold<Det>(), holdWd = ScrollHold<WdDevice>(), holdPr = ScrollHold<ProbeAsker>(); // still while scrolled down
  final sc = ScrollController();
  bool _was = false;

  @override
  void initState() {
    super.initState();
    Wardrive.I.addListener(_wdChanged);
    WdSearch.I.addListener(_wdChanged);
    sc.addListener(() {
      final now = sc.offset > 24;
      if (now != _was && mounted) setState(() => _was = now);
    });
  }

  @override
  void dispose() {
    Wardrive.I.removeListener(_wdChanged);
    WdSearch.I.removeListener(_wdChanged);
    sc.dispose();
    holdDet.dispose();
    holdWd.dispose();
    holdPr.dispose();
    super.dispose();
  }

  // the devices hunted now (hunt_delete.dart huntedNow), as of this build: on the lists whatever
  // was deleted; and as a key, so what is worked out from the lists is worked out again when the
  // hunt moves
  Set<String> _keep = const {};
  String _keepKey = '';

  /// The wardrive devices this page lists: memory's, and with a search every match the phone
  /// kept, each once; none deleted from the hunt's lists since it was heard (hunt_delete.dart).
  Map<String, WdDevice> _wdMatches() {
    bool shows(WdDevice d) => huntShows(d.mac, HuntList.wardrive, d.last, _keep);
    final out = {for (final d in Wardrive.I.devices.values) if (_match(d.mac, d.label) && shows(d)) d.key: d};
    if (q.isNotEmpty && Wardrive.I.onDb) {
      for (final d in WdSearch.I.of(q)) {
        if (_match(d.mac, d.label) && shows(d)) out.putIfAbsent(d.key, () => d);
      }
    }
    return out;
  }

  // [_wdMatches] newest first, sorted again only when the wardrive (or the search, a delete, the
  // hunt) changed: the detections, the board and the fleet change far more often and leave it
  // as it was
  List<WdDevice>? _wdSorted;
  int _wdGen = 0, _wdSortedGen = -1, _wdSortedDel = -1;
  String _wdSortedQ = '', _wdSortedKeep = '';
  void _wdChanged() => _wdGen++;

  List<WdDevice> _wdNewest() {
    final del = HuntDeletes.I.rev;
    if (_wdSorted == null || _wdSortedGen != _wdGen || _wdSortedQ != q || _wdSortedDel != del || _wdSortedKeep != _keepKey) {
      _wdSorted = _wdMatches().values.toList()..sort((a, b) => b.last.compareTo(a.last));
      _wdSortedGen = _wdGen;
      _wdSortedQ = q;
      _wdSortedDel = del;
      _wdSortedKeep = _keepKey;
    }
    return _wdSorted!;
  }

  // how many [_wdMatches] lists while the page shows another list: counted again only when the
  // wardrive, the search, a delete or the hunt changed (never sorted)
  int _wdN = 0, _wdNGen = -1, _wdNDel = -1;
  String _wdNQ = '', _wdNKeep = '';

  int _wdCount() {
    final del = HuntDeletes.I;
    if (q.isEmpty && del.none(HuntList.wardrive)) return Wardrive.I.devices.length;
    if (_wdNGen != _wdGen || _wdNQ != q || _wdNDel != del.rev || _wdNKeep != _keepKey) {
      _wdN = _wdMatches().length;
      _wdNGen = _wdGen;
      _wdNQ = q;
      _wdNDel = del.rev;
      _wdNKeep = _keepKey;
    }
    return _wdN;
  }

  bool _match(String mac, String name) {
    if (q.isEmpty) return true;
    final m = App.I.m;
    return hits(haystack('$mac $name ${m.aliasOf(mac)} ${m.nameOf(mac)}'), q);
  }

  // the devices heard probing that match the search (its MAC, its maker, a network it asked
  // for, your name for it), newest first: worked out again only when a probe request came or
  // the search changed
  List<ProbeAsker>? _prSorted;
  int _prRev = -1, _prDel = -1;
  String _prQ = '', _prKeep = '';

  List<ProbeAsker> _prNewest() {
    final l = Probes.I.live, del = HuntDeletes.I.rev;
    if (_prSorted == null || _prRev != l.rev || _prQ != q || _prDel != del || _prKeep != _keepKey) {
      _prSorted = [
        for (final a in l.askers())
          if (_match(a.mac, q.isEmpty ? '' : '${makerOf(a.mac)} ${a.nets.join(' ')}') && huntShows(a.mac, HuntList.probes, a.last.ts, _keep)) a,
      ];
      _prRev = l.rev;
      _prQ = q;
      _prDel = del;
      _prKeep = _keepKey;
    }
    return _prSorted!;
  }

  /// [d], a device's newest detection, shows in Detections: never deleted from it, detected
  /// since, or hunted. A detection's time is the phone's clock (a wardrive's flag) or the
  /// model's (the phone's plus the dashboard's offset): one ahead of the phone's is taken back to
  /// it, so neither kind shows before it is really newer (at worst the offset late).
  bool _detShows(Det d) => huntShows(d.mac, HuntList.detections, d.ts - math.max(0, App.I.m.clockOffset), _keep);

  /// How many devices Delete all takes off [list] (the one hunted stays), and whether the one
  /// hunted is in it.
  (int, bool) _inList(HuntList list) {
    var n = 0, hunted = false;
    void count(String mac, bool shows) {
      if (_keep.contains(mac.toUpperCase())) {
        hunted = true;
      } else if (shows) {
        n++;
      }
    }

    switch (list) {
      case HuntList.detections:
        // Live and History: every device detected so far, each once at its newest
        final seen = <String>{};
        for (final d in allDetections(App.I.m)) {
          if (d.source != 'fpv' && seen.add(d.mac)) count(d.mac, _detShows(d));
        }
      case HuntList.wardrive:
        for (final d in Wardrive.I.devices.values) {
          count(d.mac, huntShows(d.mac, HuntList.wardrive, d.last, _keep));
        }
      case HuntList.probes || HuntList.probesLive:
        for (final a in Probes.I.live.askers()) {
          count(a.mac, huntShows(a.mac, HuntList.probes, a.last.ts, _keep));
        }
    }
    return (n, hunted);
  }

  /// A row held (a long press, a right-click): the hunt lists' sheet for its device in [list]
  /// (hunt_delete.dart). What was deleted goes from what the lists hold still while scrolled
  /// down as well, and the page (its tabs' counts with it) is drawn again at once.
  Future<void> _hold(String mac, String name, HuntList list) async {
    final (count, hunted) = _inList(list);
    final done = await huntDelete(context, mac: mac, name: name, list: list, count: count, keepsHunted: hunted, searching: q.isNotEmpty);
    if (done == null || !mounted) return;
    final u = mac.toUpperCase();
    final keep = huntedNow();
    bool gone(String m) => done == HuntDel.one ? m.toUpperCase() == u : !keep.contains(m.toUpperCase());
    if (done == HuntDel.one || list == HuntList.detections) holdDet.drop((d) => gone(d.mac));
    if (done == HuntDel.one || list == HuntList.wardrive) holdWd.drop((d) => gone(d.mac));
    if (done == HuntDel.one || list == HuntList.probes) holdPr.drop((a) => gone(a.mac));
    setState(() {});
  }

  Future<void> _type() async {
    final v = await askText(context, 'Hunt a MAC', '', hint: 'aa:bb:cc:dd:ee:ff');
    if (v == null || !mounted) return;
    final mac = normMac(v);
    if (mac == null) {
      showToast(context, const SnackBar(content: Text('Not a MAC address')));
      return;
    }
    await startDeviceHunt(context, mac);
  }

  @override
  Widget build(BuildContext context) {
    final m = App.I.m, b = Board.I;
    return ShownBuilder(
      // drawn at most four times a second, as the Feed: the lists change with every line
      every: const Duration(milliseconds: 250),
      listenable: Listenable.merge([m, b, Wardrive.I, WdSearch.I, Probes.I.live, HuntDeletes.I]),
      builder: (context, _) {
        final now = m.now;
        _keep = huntedNow();
        _keepKey = _keep.join(',');
        // the same detections as Devices > Detect (every board's, and the Remote ID drones),
        // each device once at its newest; none deleted from the hunt's lists since
        final seen = <String>{};
        final detsAll = <Det>[];
        var hiddenDet = false; // one or more left out, deleted
        for (final d in allDetections(m)) {
          // (FPV finds have no MAC to hunt: they stay on Detect and the FPV page; nor has someone a
          // mesh sensor caught: they stay on the Feed, Sensors and the map, where the sensor puts them)
          if (d.source == 'fpv' || isSensed(d.type) || !seen.add(d.mac) || !_match(d.mac, m.nameOf(d.mac)) || (live && now - d.ts >= detLiveS)) continue;
          if (_detShows(d)) {
            detsAll.add(d);
          } else {
            hiddenDet = true;
          }
        }
        // held while scrolled down (rows do not move under the finger), live again at the top
        final scrolled = sc.hasClients && sc.offset > 24;
        final (dets, freshDet) = _held(holdDet, detsAll, scrolled && src == 0);
        // the devices heard lately (memory), and with a search every match the phone kept:
        // listed newest first on Wardrive; on Detections only how many (tens of thousands,
        // sorted on every change of the feed, held up the page)
        final List<WdDevice> wd;
        final int freshWd, wdCount;
        if (src == 1) {
          (wd, freshWd) = _held(holdWd, _wdNewest(), scrolled);
          wdCount = wd.length;
        } else {
          (wd, freshWd) = holdWd.show(const []); // (not on view: no snapshot kept)
          wdCount = _wdCount();
        }
        // every device heard probing, newest first (each row built as it scrolls into view, so
        // the list is never cut however many there are); on the other sources only how many
        final List<ProbeAsker> pr;
        final int freshPr, prCount;
        if (src == 2) {
          (pr, freshPr) = _held(holdPr, _prNewest(), scrolled);
          prCount = pr.length;
        } else {
          (pr, freshPr) = holdPr.show(const []);
          prCount = q.isEmpty && HuntDeletes.I.none(HuntList.probes) ? Probes.I.live.devices : _prNewest().length;
        }
        final recon = b.unified; // the board here hunts (a Recon, or the OUI SPY build of its firmware)
        final huntingOn = recon && b.modeId == 'foxhunter' ? b.ctl.foxTarget : '';
        // a probe hunt: the device probing for a network (its target reads as the network's name)
        final probing = recon && b.modeId == 'foxhunter' && huntingOn.isEmpty ? b.ctl.foxProbeName : '';
        final ph = b.ctl.probeHunt, heard = ph.newest;
        final wall = clockNow(); // (probe requests keep the phone's time)
        final refused = probeRefusalText(b);
        final car = CarSplit.of(context); // a car's low, wide screen: all this beside the list
        final sources = Seg<int>(
          items: [(0, 'Detections ${dets.length}'), (1, 'Wardrive $wdCount'), (2, 'Probes $prCount')],
          value: src,
          onChanged: (v) => setState(() => src = v),
        );
        final when = Seg<bool>(items: const [(true, 'Live'), (false, 'History')], value: live, onChanged: (v) => setState(() => live = v));
        // by network: whatever device probes for one, from here alone (a row is its own device);
        // one slim line, the rows stay where they were. While it runs it says so, with STOP
        final anyNet = _AnyNet(
          probing: probing,
          off: refused.isNotEmpty && probing.isEmpty,
          onTap: probing.isNotEmpty ? () => openFoxHuntMap(context) : () => pickProbeHunt(context, probes: widget.probes),
        );
        final refusal = Text(refused, key: const ValueKey('probeRefused'), style: T.meta.copyWith(fontSize: 12.5, height: 1.4, color: C.amber));
        final newTag = newRowsTag(src == 0 ? freshDet : (src == 1 ? freshWd : freshPr), () => sc.animateTo(0, duration: const Duration(milliseconds: 250), curve: Curves.easeOut));
        Widget page(Widget list) => !car
            ? list
            : CarSplit(
                side: [
                  if (huntingOn.isNotEmpty) _CarHunt(mac: huntingOn),
                  sources,
                  if (src == 0) when,
                  if (src == 2) anyNet,
                  if (src == 2 && refused.isNotEmpty) refusal,
                  CarWrap(
                    children: [
                      Btn('Map', key: const ValueKey('foxMapOpen'), icon: Ph.mapTrifold, onTap: () => openFoxHuntMap(context)),
                      Btn('MAC', icon: Ph.keyboard, kind: BtnKind.ghost, onTap: _type),
                    ],
                  ),
                ],
                child: list,
              );
        final head = car ? <Widget>[const SizedBox(height: 8), newTag] : <Widget>[
          // one short line: what the Recon hunts, else how to hunt
          Panel(
            edge: huntingOn.isNotEmpty || probing.isNotEmpty ? C.green : null,
            margin: const EdgeInsets.fromLTRB(16, 6, 16, 2),
            padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 7),
            // the hunt running: its foxhunt map
            onTap: huntingOn.isNotEmpty || probing.isNotEmpty ? () => openFoxHuntMap(context) : null,
            child: Row(
              children: [
                huntMark(15, huntingOn.isNotEmpty || probing.isNotEmpty ? C.green : C.silk),
                const SizedBox(width: 8),
                Expanded(
                  // (it wraps: a network's name is never cut short)
                  child: Text(
                    huntingOn.isNotEmpty
                        ? '${b.named} hunting $huntingOn${b.ctl.foxTracking ? ', ${b.ctl.foxRssi} dBm' : ''}. Tap to open, STOP to end it.'
                        : probing.isNotEmpty
                        ? '${b.named} hunting any device probing for $probing${heard != null && probeSame(probing, ph.ssid) ? ', ${heard.$2} dBm ${foxAgeText(wall - heard.$1)} ago' : ''}. Tap to open, STOP to end it.'
                        : 'Tap a device to hunt it${recon ? ' on ${b.who}' : ''}.${b.family == BoardFamily.recon ? ' A yagi gives a bearing, the omni just proximity.' : ''}',
                    style: T.meta.copyWith(fontSize: 12),
                  ),
                ),
                if (huntingOn.isNotEmpty || probing.isNotEmpty) ...[const SizedBox(width: 8), StopHuntButton(name: huntingOn.isNotEmpty ? m.nameOf(huntingOn) : probing)],
                // the hunt on a map of its own, the whole screen (fox_hunt_map.dart)
                const SizedBox(width: 6),
                _MapChip(onTap: () => openFoxHuntMap(context)),
              ],
            ),
          ),
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 10, 16, 0),
            child: Row(
              children: [
                Expanded(child: sources),
                const SizedBox(width: 8),
                Btn('MAC', icon: Ph.keyboard, kind: BtnKind.ghost, onTap: _type),
              ],
            ),
          ),
          if (src == 0)
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 8, 16, 0),
              child: when,
            ),
          if (src == 2)
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 8, 16, 0),
              child: Align(alignment: Alignment.centerLeft, child: anyNet),
            ),
          if (src == 2 && refused.isNotEmpty)
            Padding(
              padding: const EdgeInsets.fromLTRB(18, 6, 16, 0),
              child: refusal,
            ),
          const SizedBox(height: 8),
          newTag,
        ];
        if (src == 2) {
          // the devices heard probing: the live page's rows, each with every network it asked
          // for; a tap opens FIND IT on it, HUNT hunts it, by its MAC, HUNTING on the one hunted
          return page(ListView.builder(
            controller: sc,
            padding: const EdgeInsets.only(bottom: 30),
            itemCount: head.length + (pr.isEmpty ? 1 : pr.length),
            itemBuilder: (context, i) {
              if (i < head.length) return head[i];
              if (pr.isEmpty) {
                return Padding(
                  padding: const EdgeInsets.all(20),
                  child: Text(
                    q.isNotEmpty && Probes.I.live.devices > 0
                        ? 'No device heard probing matches "$q".'
                        : Probes.I.live.devices > 0
                        // every one deleted (hunt_delete.dart)
                        ? _deletedText(HuntList.probes)
                        : 'No probe requests heard yet. ${probesLiveWhere()}',
                    style: T.meta,
                  ),
                );
              }
              final k = i - head.length, a = pr[k];
              return _OutlineRow(
                first: k == 0,
                last: k == pr.length - 1,
                child: HeardRow(
                  a.last,
                  now: wall,
                  known: probeKnown(a.mac),
                  rule: k > 0,
                  nets: a.nets,
                  hunted: a.mac == huntingOn,
                  onTap: () => startDeviceHunt(context, a.mac, title: m.labelOf(a.mac, Lookup.I.vendor(a.mac) ?? '')),
                  onHunt: () => startDeviceHunt(context, a.mac, title: m.labelOf(a.mac, Lookup.I.vendor(a.mac) ?? '')),
                  // its name (a device heard probing tagged "eli", say) changed from its row; the
                  // search looks again, the new name in it
                  onRename: () async {
                    if (await askRenameDevice(context, a.mac) && mounted) setState(() => _prRev = -1);
                  },
                  // that device off the hunt's lists, or every one in Probes (hunt_delete.dart)
                  onLongPress: () => _hold(a.mac, probeKnown(a.mac).alias, HuntList.probes),
                ),
              );
            },
          ));
        }
        return page(ListView(
          controller: sc,
          padding: const EdgeInsets.only(bottom: 30),
          children: [
            ...head,
            if (src == 0) ...[
              if (dets.isEmpty)
                Padding(
                  padding: const EdgeInsets.all(20),
                  child: Text(
                    // every one here deleted (hunt_delete.dart), else nothing caught (lately)
                    hiddenDet
                        ? _deletedText(HuntList.detections)
                        : (live ? 'Nothing detected in the last 5 minutes. History has everything.' : 'No detections yet. What any node catches shows here.'),
                    style: T.meta,
                  ),
                )
              else
                Group(
                  children: [
                    for (final t in dets.take(80))
                      Tile(
                        icon: t.type == 'RID' ? Ph.drone : (t.dom == 'wifi' ? Ph.wifiHigh : Ph.bluetooth),
                        color: now - t.ts < 60 ? C.red : C.muted,
                        title: m.nameOf(t.mac).isNotEmpty ? m.nameOf(t.mac) : (t.descr.isNotEmpty ? t.descr : t.mac),
                        titleColor: t.mac == huntingOn ? C.green : null,
                        subtitle: _macLine(t.mac, [_ago(now - t.ts), if (t.node.isNotEmpty) m.nodeName(t.node)]),
                        trailing: _tail(t.rssi, t.mac, m.nameOf(t.mac).isNotEmpty ? m.nameOf(t.mac) : t.descr),
                        onTap: () => startDeviceHunt(context, t.mac, title: m.nameOf(t.mac).isNotEmpty ? m.nameOf(t.mac) : t.descr),
                        // that device off the hunt's lists, or every one in Detections
                        onLongPress: () => _hold(t.mac, m.nameOf(t.mac).isNotEmpty ? m.nameOf(t.mac) : t.descr, HuntList.detections),
                      ),
                  ],
                ),
            ] else ...[
              if (wd.isEmpty)
                Padding(
                  padding: const EdgeInsets.all(20),
                  child: Text(
                    // every one here deleted (hunt_delete.dart), else none heard yet
                    q.isEmpty && Wardrive.I.devices.isNotEmpty
                        ? _deletedText(HuntList.wardrive)
                        : 'No wardrive sightings yet. Start a wardrive under Devices, Wardrive.',
                    style: T.meta,
                  ),
                )
              else
                Group(
                  children: [
                    for (final d in wd.take(80))
                      Tile(
                        icon: d.isWifi ? Ph.wifiHigh : (d.kind == 'ble' ? Ph.bluetooth : Ph.broadcast),
                        color: d.isWifi ? C.sky : C.violet,
                        title: d.label,
                        titleColor: d.mac.toUpperCase() == huntingOn ? C.green : null,
                        subtitle: _macLine(d.mac.toUpperCase(), [
                          if (d.band.isNotEmpty) d.band == '2.4' || d.band == '5' ? '${d.band} GHz' : d.band.toUpperCase(),
                          if (d.ch != null) 'ch ${d.ch}',
                          _ago(now - d.last),
                        ]),
                        trailing: _tail(d.rssi, d.mac, d.label),
                        onTap: () => startDeviceHunt(context, d.mac, title: d.label),
                        // that device off the hunt's lists, or every one in Wardrive
                        onLongPress: () => _hold(d.mac, d.label, HuntList.wardrive),
                      ),
                  ],
                ),
            ],
          ],
        ));
      },
    );
  }
}

/// The hunt that runs, over the keys beside the list on a car's screen: the device, how loud it is,
/// STOP; a tap opens its map.
class _CarHunt extends StatelessWidget {
  const _CarHunt({required this.mac});
  final String mac;
  @override
  Widget build(BuildContext context) {
    final b = Board.I, m = App.I.m;
    return Panel(
      edge: C.green,
      margin: EdgeInsets.zero,
      padding: const EdgeInsets.all(9),
      onTap: () => openFoxHuntMap(context),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            children: [
              huntMark(20, C.green),
              const SizedBox(width: 8),
              Expanded(child: Text(detectionWhat(mac) ?? m.labelOf(mac), style: T.row)),
            ],
          ),
          const SizedBox(height: 6),
          Text(b.ctl.foxTracking ? '${b.ctl.foxRssi} dBm' : 'Listening', style: T.num.copyWith(color: b.ctl.foxTracking ? C.rssi(b.ctl.foxRssi) : C.soft)),
          const SizedBox(height: 8),
          StopHuntButton(name: m.nameOf(mac)),
        ],
      ),
    );
  }
}

/// What a list says with every device in it deleted (hunt_delete.dart).
String _deletedText(HuntList list) => switch (list) {
  HuntList.detections => 'Deleted from this list: a device shows again once it is detected again.',
  HuntList.wardrive => 'Deleted from this list: a device shows again once it is heard again.',
  _ => 'Deleted from this list: a device shows again once it probes again.',
};

/// A Detections or Wardrive row's line under its name: its MAC whole on one line (it shrinks to
/// fit rather than break between its bytes), then [facts] beside it or under it.
Widget _macLine(String mac, List<String> facts) => Wrap(
  spacing: 8,
  runSpacing: 1,
  children: [
    FittedBox(
      fit: BoxFit.scaleDown,
      alignment: Alignment.centerLeft,
      child: Text(mac, maxLines: 1, softWrap: false, style: T.code.copyWith(fontSize: 11.5)),
    ),
    if (facts.isNotEmpty) Text(facts.join('  '), style: T.code.copyWith(fontSize: 11.5)),
  ],
);

/// A Detections or Wardrive row's end: its signal, then its HUNT (the raccoon: row_hunt.dart).
Widget _tail(int? rssi, String mac, String title) => Row(
  mainAxisSize: MainAxisSize.min,
  children: [
    if (rssi != null) ...[Text('$rssi', style: T.code.copyWith(color: C.rssi(rssi), fontWeight: FontWeight.w600)), const SizedBox(width: 10)],
    RowHunt(mac.toUpperCase(), title: title),
  ],
);

/// The rows to show from [h]: [live] at the top, the snapshot it took while [scrolled].
(List<R>, int) _held<R>(ScrollHold<R> h, List<R> live, bool scrolled) {
  if (!scrolled) {
    h.show(live); // (at the top: drops any snapshot)
    return (live, 0);
  }
  return h.holdNow(live);
}

String _ago(double s) {
  if (s < 0) s = 0;
  if (s < 60) return '${s.round()}s ago';
  if (s < 3600) return '${(s / 60).round()}m ago';
  if (s < 86400) return '${(s / 3600).round()}h ago';
  return '${(s / 86400).round()}d ago';
}

/// MAP: the foxhunt map, the hunt on a map of its own (fox_hunt_map.dart).
class _MapChip extends StatelessWidget {
  const _MapChip({required this.onTap});
  final VoidCallback onTap;
  @override
  Widget build(BuildContext context) => Material(
    color: C.accent.withValues(alpha: 0.08),
    shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(3), side: BorderSide(color: C.accent.withValues(alpha: 0.5))),
    clipBehavior: Clip.antiAlias,
    child: InkWell(
      key: const ValueKey('foxMapOpen'),
      onTap: onTap,
      child: Padding(
        padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
        child: Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            Icon(Ph.mapTrifold, size: 14, color: C.accent),
            const SizedBox(width: 5),
            Text('MAP', style: T.silk.copyWith(fontSize: 11, letterSpacing: 1.0, fontWeight: FontWeight.w700, color: C.accent)),
          ],
        ),
      ),
    ),
  );
}

/// ANY DEVICE PROBING FOR A NETWORK: a network heard asked for, or one typed, whatever device
/// probes for it hunted (probe_hunt.dart pickProbeHunt): the one way to start that hunt here. While
/// it runs ([probing], its network): HUNTING ANY DEVICE PROBING FOR and the network's name, green,
/// a tap opening FIND IT on it, with STOP. Greyed, taking no taps, on a board that refused probe
/// hunts ([off]).
class _AnyNet extends StatelessWidget {
  const _AnyNet({required this.onTap, this.probing = '', this.off = false});
  final VoidCallback onTap;
  final String probing;
  final bool off;
  @override
  Widget build(BuildContext context) {
    final on = probing.isNotEmpty;
    final c = on ? C.green : C.accent;
    final chip = Material(
      color: c.withValues(alpha: 0.08),
      shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(3), side: BorderSide(color: c.withValues(alpha: 0.5))),
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        key: const ValueKey('probeAny'),
        onTap: onTap,
        child: Padding(
          padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              on ? huntMark(14, c) : Icon(Ph.wifiHigh, size: 14, color: c),
              const SizedBox(width: 7),
              Flexible(
                // (the name as it is, capitals kept, never cut: it wraps)
                child: Text.rich(
                  TextSpan(
                    children: [
                      TextSpan(text: on ? 'HUNTING ANY DEVICE PROBING FOR ' : 'ANY DEVICE PROBING FOR A NETWORK'),
                      if (on) TextSpan(text: probing, style: T.row.copyWith(fontSize: 12.5, letterSpacing: 0, color: C.text)),
                    ],
                  ),
                  key: const ValueKey('probeAnyText'),
                  style: T.silk.copyWith(fontSize: 10.5, letterSpacing: 1.0, fontWeight: FontWeight.w700, color: c, height: 1.25),
                ),
              ),
              const SizedBox(width: 4),
              Icon(Ph.caretRight, size: 13, color: c),
            ],
          ),
        ),
      ),
    );
    final entry = off ? IgnorePointer(child: Opacity(opacity: 0.4, child: chip)) : chip;
    if (!on) return entry;
    return Wrap(spacing: 8, runSpacing: 6, crossAxisAlignment: WrapCrossAlignment.center, children: [entry, StopHuntButton(name: probing)]);
  }
}

/// A row of a list built as it scrolls into view that still reads as one outline, as a
/// [Group]'s rows do: the outline's sides on every row, its top and corner marks on the first,
/// its bottom and theirs on the last (each row after the first draws the rule above it).
class _OutlineRow extends StatelessWidget {
  const _OutlineRow({required this.first, required this.last, required this.child});
  final bool first, last;
  final Widget child;

  @override
  Widget build(BuildContext context) {
    const side = BorderSide(color: C.silkLine);
    return Padding(
      padding: EdgeInsets.fromLTRB(16, 0, 16, last ? 8 : 0),
      child: CustomPaint(
        foregroundPainter: _EndMarks(first, last),
        child: DecoratedBox(
          decoration: BoxDecoration(
            color: C.bg.withValues(alpha: 0.72),
            border: Border(left: side, right: side, top: first ? side : BorderSide.none, bottom: last ? side : BorderSide.none),
          ),
          child: child,
        ),
      ),
    );
  }
}

/// A [Panel]'s corner marks: the top two on an outline's first row, the bottom two on its last.
class _EndMarks extends CustomPainter {
  const _EndMarks(this.top, this.bottom);
  final bool top, bottom;

  @override
  void paint(Canvas canvas, Size s) {
    if (!top && !bottom) return;
    const k = 7.0;
    final p = Paint()
      ..color = C.silkMark
      ..strokeWidth = 1.4
      ..style = PaintingStyle.stroke
      ..strokeCap = StrokeCap.square;
    for (final (x, y, dx, dy) in [
      if (top) ...[(0.0, 0.0, 1.0, 1.0), (s.width, 0.0, -1.0, 1.0)],
      if (bottom) ...[(0.0, s.height, 1.0, -1.0), (s.width, s.height, -1.0, -1.0)],
    ]) {
      canvas.drawLine(Offset(x, y), Offset(x + dx * k, y), p);
      canvas.drawLine(Offset(x, y), Offset(x, y + dy * k), p);
    }
  }

  @override
  bool shouldRepaint(_EndMarks o) => o.top != top || o.bottom != bottom;
}
