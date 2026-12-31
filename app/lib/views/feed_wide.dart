// The Feed's rows on a wide window (the Mac app, a tablet on its side): the width between a
// device's name and its time filled with what is known of it, laid across in columns that line
// up from row to row under a header, every row the same two lines high. Its name or the network
// it is first (and its MAC), then what it is (the filter or watch rule that caught it, its
// maker, a random address, and what only it says: its other names, the networks it asks for),
// its radio (band, channel and security, then its standard; Bluetooth's company, then appearance
// and power), its vendor IEs or services (a drone's Remote ID: its serial and operator), who
// heard it, when, and how loud. A narrower list (a phone) keeps its own row. Someone a mesh
// sensor saw has no radio: what the sensor read stands in for it, and how far they were for the
// signal.
//
// Read from memory only (dev_intel.dart), never the database: the list is drawn again with
// every line. A detected device's intel is its record in the phone's store, the one its
// device page reads; a wardriven device's is its wardrive record, the one its sheet reads.
import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../data/det_kinds.dart' show isSensed, kindOf;
import '../data/dev_intel.dart';
import '../data/mesh_sensors.dart' show senseDesc, senseNodeOf;
import '../data/odid.dart' show dsPing;
import '../data/probe_intel.dart' show shortMaker;
import '../data/store.dart';
import '../data/wardrive.dart';
import '../data/watch.dart' show supportingSigns, typeLabel;
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'devices_view.dart' show caughtOf, rowDom;
import 'pinch_zoom.dart';
import 'wardrive_view.dart' show secColor, wdColor;
import 'wd_flag.dart' show wdFlag;

/// The columns at a list's width: null below [from] (the list keeps its narrow row). From
/// [fullFrom] every column has its own; between, the vendor IEs or services go under the
/// radio and the nodes after the MAC.
class FeedCols {
  const FeedCols._(this.full);
  final bool full;

  static const from = 960.0, fullFrom = 1180.0;
  static const gap = 12.0, seenW = 118.0, signalW = 104.0;

  static FeedCols? of(double width) => width >= fullFrom ? const FeedCols._(true) : (width >= from ? const FeedCols._(false) : null);

  // its name or network (and MAC), what it is, radio, vendor IEs / services, heard by (then
  // seen, signal) (sized so each holds its usual line whole from a window about 1370 wide, the
  // rail beside it). No column of names of its own: it said the row's name over again.
  List<int> get _flex => full ? const [36, 42, 38, 28, 18] : const [26, 30, 30];

  List<String> get labels => full
      ? const ['Names / networks', 'What it is', 'Radio', 'IEs / services', 'Heard by', 'Seen', 'Signal']
      : const ['Names / networks', 'What it is', 'Radio', 'Seen', 'Signal'];

  /// One row: [lead] in the icon's slot ([icon] wide), then the cells, in [labels]' order.
  Widget row({required double icon, required Widget lead, required List<Widget> cells}) {
    final f = _flex;
    assert(cells.length == f.length + 2);
    return Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        SizedBox(width: icon, child: lead),
        const SizedBox(width: 12),
        for (final (i, n) in f.indexed) ...[
          if (i > 0) const SizedBox(width: gap),
          Expanded(flex: n, child: cells[i]),
        ],
        const SizedBox(width: gap),
        SizedBox(width: seenW, child: cells[f.length]),
        const SizedBox(width: gap),
        SizedBox(width: signalW, child: cells[f.length + 1]),
      ],
    );
  }
}

/// The columns' names over the list (nothing on a narrow list).
class FeedHead extends StatelessWidget {
  const FeedHead({super.key, this.zoom = 1});
  final int zoom;
  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      final cols = FeedCols.of(box.maxWidth);
      if (cols == null) return const SizedBox.shrink();
      final l = cols.labels;
      return Padding(
        padding: const EdgeInsets.fromLTRB(16, 0, 16, 6),
        child: cols.row(
          icon: RowZoom.of(zoom).icon,
          lead: const SizedBox.shrink(),
          cells: [
            for (final (i, t) in l.indexed) Text(t.toUpperCase(), textAlign: i == l.length - 1 ? TextAlign.end : null, style: T.silk.copyWith(fontSize: 9.5)),
          ],
        ),
      );
    },
  );
}

TextStyle _t(Color c, {FontWeight? w}) => TextStyle(fontFamily: sans, color: c, fontSize: 12.5, height: 1.35, fontWeight: w);
TextStyle get _lab => T.silk.copyWith(fontSize: 9.5, height: 1.6);
const _dot = TextSpan(text: ' \u00b7 ', style: TextStyle(fontFamily: sans, color: C.faint, fontSize: 12.5, height: 1.35));

/// A tag in a line of text.
InlineSpan _tag(String label, Color c) => WidgetSpan(
  alignment: PlaceholderAlignment.middle,
  child: Padding(padding: const EdgeInsets.only(right: 2), child: Tag(label, color: c)),
);

/// Parts joined by a faint dot into one line that wraps only when it must; nothing when there
/// are none.
Widget? _line(List<InlineSpan> parts) {
  if (parts.isEmpty) return null;
  return Text.rich(TextSpan(children: [for (final (i, p) in parts.indexed) ...[if (i > 0) _dot, p]]));
}

Widget _cell(List<Widget?> lines) => Column(
  crossAxisAlignment: CrossAxisAlignment.start,
  children: [
    for (final (i, l) in lines.whereType<Widget>().indexed) Padding(padding: EdgeInsets.only(top: i == 0 ? 0 : 2), child: l),
  ],
);

/// A Wi-Fi standard in a few letters ('ax' is Wi-Fi 6).
String _std(String s) => switch (s) {
  'ax' => 'Wi-Fi 6',
  'ac' => 'Wi-Fi 5',
  'n' => 'Wi-Fi 4',
  'be' => 'Wi-Fi 7',
  _ => s.isEmpty ? '' : '802.11$s',
};

/// One device of the Feed on a wide list. [r] is the list's row (devices_view.dart): a
/// detected device, or a wardriven one ("wd", with its record as "dev").
class FeedWideRow extends StatelessWidget {
  const FeedWideRow(this.r, {super.key, required this.cols, this.zoom = 1, required this.onTap, this.onLongPress});
  final Map<String, dynamic> r;
  final FeedCols cols;
  final int zoom;
  final VoidCallback onTap;

  /// A long press or a right click: delete it (det_menu.dart).
  final VoidCallback? onLongPress;

  @override
  Widget build(BuildContext context) {
    final z = RowZoom.of(zoom);
    final m = App.I.m;
    final mac = '${r['mac']}'.toUpperCase();
    final dom = rowDom(r);
    final kind = '${r['wd'] ?? ''}';
    final type = '${r['type'] ?? ''}', descr = '${r['descr'] ?? ''}';
    final wd = kind.isEmpty ? null : (r['dev'] is WdDevice ? r['dev'] as WdDevice : Wardrive.I.devices['$kind|$mac']);
    final drone = kind.isEmpty && (type.toUpperCase() == 'RID' || descr.startsWith('DRONE')) && !dsPing(descr);
    final dr = drone ? m.droneOf(mac) : null;
    // someone a mesh sensor saw (a radar's person): no radio, no maker, no signal; what the
    // sensor read in their place (mesh_sensors.dart)
    final sensed = kind.isEmpty && isSensed(type);
    final sd = sensed ? senseDesc(descr) : null;
    final x = wd != null ? DevIntel.wd(wd) : DevIntel.record(mac, MeshStore.I.devices[mac] ?? _recordOf(r), info: m.targets[mac]?.info);
    final last = (r['last'] as num?)?.toDouble() ?? x.last;
    final best = (r['best'] as num?)?.toInt();
    // as often as its record says (the device page's Detections), when that is more than the list's
    final hits = math.max((r['hits'] as num?)?.toInt() ?? 0, x.hits);
    // who heard it; someone a mesh sensor saw, that sensor (no node heard them over the air)
    final sn = sensed ? senseNodeOf(mac) : null;
    final ids = sn != null ? [sn] : (x.nodes.isNotEmpty ? x.nodes : [for (final n in (r['nodes'] as List? ?? const [])) '$n']);
    // its name; a maker's legal name, short (the whole of it is under WHAT IT IS). Someone a mesh
    // sensor saw: its name if you gave it one, else what it is ("Presence detected"), whole on one
    // line: the sensor that saw them is under HEARD BY (after the MAC on a narrower list)
    final alias = sensed ? m.aliasOf(mac).trim() : '';
    final named = sensed
        ? (alias.isNotEmpty ? alias : (kindOf(type, m.targets[mac]?.match ?? 'radar')?.what ?? 'Presence detected'))
        : deviceTitle(mac, '${r['name'] ?? ''}'.isNotEmpty ? '${r['name']}' : descr);
    final title = named == x.maker ? shortMaker(named) : named;
    final group = m.groupOf[mac] ?? '';
    // the narrow row's colours (a drone's own, as the detection rows draw it)
    final color = kind.isEmpty ? (drone ? C.hot : C.dom(dom)) : (wd != null ? wdColor(wd) : C.muted);

    // NAMES / NETWORKS: its name or the network it is (and group), its MAC (and on the narrower
    // list who heard it)
    final names = [for (final n in ids) m.nodeName(n)].join(', ');
    final device = _cell([
      Text.rich(TextSpan(children: [TextSpan(text: title, style: T.row), if (group.isNotEmpty) ...[const TextSpan(text: '  '), _tag(group, C.orange)]])),
      Text(cols.full || names.isEmpty ? mac : '$mac  ·  $names', style: T.code),
    ]);

    // WHAT IT IS, two lines: what caught it (or, with nothing caught, its maker), then its
    // maker, a random address and the signs that back the catch up
    final top = <InlineSpan>[], under = <InlineSpan>[];
    if (sd != null) {
      // what the sensor saw (a person), and how many it saw at once
      final k = kindOf(type, m.targets[mac]?.match ?? 'radar');
      top.add(
        TextSpan(
          children: [
            TextSpan(text: 'SENSE  ', style: _lab.copyWith(color: C.person)),
            TextSpan(text: k?.what ?? 'Presence detected', style: _t(C.person, w: FontWeight.w600)),
          ],
        ),
      );
      if ((sd.people ?? 1) > 1) top.add(TextSpan(text: '${sd.people} people', style: _t(C.person)));
    } else if (drone) {
      top.add(_tag('Remote ID', C.hot));
      final make = dr == null ? '' : (dr.maker.isNotEmpty ? dr.maker : dr.alias);
      if (make.isNotEmpty) top.add(TextSpan(text: make, style: _t(C.amber, w: FontWeight.w600)));
      if (dr != null && dr.ua.isNotEmpty) under.add(TextSpan(text: dr.ua, style: _t(C.soft)));
    } else {
      InlineSpan? caught;
      if (wd == null) {
        // a filter catch: the filter's own words when the title is not already them
        final c = caughtOf(type, descr);
        final words = c != title && c != 'Unknown' ? c : (typeLabel[type.toUpperCase()] ?? 'Signature catch');
        caught = TextSpan(
          children: [
            if (type.isNotEmpty) TextSpan(text: '${type.toUpperCase()}  ', style: _lab.copyWith(color: C.hot)),
            TextSpan(text: words, style: _t(C.hot, w: FontWeight.w600)),
          ],
        );
      } else if (wdFlag(wd) case final f?) {
        caught = TextSpan(
          children: [
            TextSpan(text: 'WATCH  ', style: _lab.copyWith(color: C.hot)),
            TextSpan(text: f, style: _t(C.hot, w: FontWeight.w600)),
          ],
        );
      }
      // its maker (a wardriven Bluetooth device's is the company in its advert), and a random
      // address whether or not the maker shows through it
      final made = <InlineSpan>[
        if (x.maker.isNotEmpty) TextSpan(text: x.maker, style: _t(C.amber)),
        if (x.random) _tag('Random MAC', C.amber),
        if (x.maker.isEmpty && !x.random) TextSpan(text: 'Unregistered prefix', style: _t(C.orange)),
      ];
      // the signs that back an OUI hit up (they never detect alone): named in full on hover and
      // on the device page
      if (dom == 'zigbee' || kind == 'zigbee') made.add(TextSpan(text: '802.15.4', style: _t(C.lime)));
      // the signs that back an OUI hit up (they never detect alone): a seal and how many, named
      // in full on hover and on the device page
      final signs = wd != null ? supportingSigns({if (wd.mfr != null) 'cid': wd.mfr!.toRadixString(16), 'uuids': wd.svc}) : supportingSigns(m.targets[mac]?.info);
      final seal = signs.isEmpty
          ? null
          : WidgetSpan(
              alignment: PlaceholderAlignment.middle,
              child: Tooltip(
                message: 'Backed up by\n${signs.join('\n')}',
                child: Row(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    const SizedBox(width: 6),
                    const Icon(PhF.sealCheck, size: 14, color: C.green),
                    const SizedBox(width: 2),
                    Text('${signs.length}', style: T.code.copyWith(fontSize: 11, color: C.green, fontWeight: FontWeight.w600)),
                  ],
                ),
              ),
            );
      // the seal beside the maker (the line with room)
      final withSeal = [...made, ?seal];
      if (caught != null) {
        top.add(caught);
        under.addAll(withSeal);
      } else {
        top.addAll(withSeal);
      }
    }

    // RADIO, two lines: band, channel and security, then the standard and what else it says;
    // Bluetooth's company (when it is not the maker) and appearance, then its power
    final radio = <Widget?>[];
    if (sd != null) {
      // a sensed person: the radar that saw them, then their pulse and breathing as it read them
      final sk = (m.targets[mac]?.match ?? 'radar').trim().toLowerCase();
      radio.add(_line([TextSpan(text: sk == 'radar' ? 'mmWave radar' : (kindOf(type, sk)?.what ?? 'Sensor'), style: _t(C.person, w: FontWeight.w600))]));
      radio.add(_line([
        if (sd.hr != null) TextSpan(text: '${sd.hr} bpm', style: _t(C.person)),
        if (sd.br != null) TextSpan(text: '${sd.br} breaths/min', style: _t(C.person)),
        if (sd.lux != null) TextSpan(text: '${sd.lux} lx', style: _t(C.soft)),
      ]));
    } else if (dr != null) {
      String n(double? v, String u) => v == null ? '' : '${v.round()} $u';
      radio.add(_line([
        if (dr.alt != null) TextSpan(text: 'alt ${n(dr.alt, 'm')}', style: _t(C.sky)),
        if (dr.hagl != null) TextSpan(text: '${n(dr.hagl, 'm')} up', style: _t(C.sky)),
        if (dr.spd != null) TextSpan(text: '${dr.spd!.toStringAsFixed(1)} m/s', style: _t(C.sky)),
      ]));
      radio.add(_line([
        if (dr.status.isNotEmpty) TextSpan(text: dr.status, style: _t(C.pink)),
        if (dr.pilotDist != null) TextSpan(text: 'pilot ${dr.pilotDist} m away', style: _t(C.pink)),
      ]));
    } else if (x.wifi) {
      radio.add(_line([
        if (x.band.isNotEmpty) TextSpan(text: x.band, style: _t(C.sky, w: FontWeight.w600)),
        if (x.ch != null) TextSpan(text: 'ch ${x.ch}', style: _t(C.sky)),
        if (x.sec.isNotEmpty) TextSpan(text: x.sec, style: _t(secColor(x.sec), w: FontWeight.w600)),
      ]));
      radio.add(_line([
        if (x.std.isNotEmpty) TextSpan(text: _std(x.std), style: _t(C.soft)),
        if (x.hidden) TextSpan(text: 'hidden', style: _t(C.amber)),
        if (x.wps) TextSpan(text: 'WPS on', style: _t(C.amber)),
        if (x.cc.isNotEmpty) TextSpan(text: x.cc, style: _t(C.soft)),
      ]));
    } else {
      radio.add(_line([
        // the advert's company, unless it is the maker already shown
        for (final c in x.companies)
          if (c != x.maker) TextSpan(text: c, style: _t(C.violet, w: FontWeight.w600)),
        if (x.ch != null && (dom == 'zigbee' || kind == 'zigbee')) TextSpan(text: 'ch ${x.ch}', style: _t(C.lime)),
      ]));
      radio.add(_line([
        if (x.appearance.isNotEmpty) TextSpan(text: x.appearance, style: _t(C.soft)),
        if (x.tx != null) TextSpan(text: 'TX ${x.tx} dBm', style: _t(C.soft)),
      ]));
    }

    // what the row's name says already is never said again (a hidden network says so in its name
    // and its radio)
    final said = {title.toLowerCase(), named.toLowerCase(), '(hidden)'};
    bool fresh(String s) => s.trim().isNotEmpty && said.add(s.trim().toLowerCase());

    // VENDOR IEs (an access point's chipset and software) or Bluetooth services; a drone's, what
    // its Remote ID frame (a vendor IE, or service data) says: its serial, its operator's ID
    final extra = x.wifi ? [for (final i in x.ies) shortMaker(i)] : x.services;
    final extraLine = _line([
      if (dr != null && fresh(dr.serial)) TextSpan(text: dr.serial, style: T.code.copyWith(color: C.accent)),
      if (dr != null && dr.op.isNotEmpty) TextSpan(children: [TextSpan(text: 'OPERATOR  ', style: _lab), TextSpan(text: dr.op, style: _t(C.accent))]),
      if (extra.isNotEmpty) TextSpan(text: extra.join(', '), style: _t(C.soft)),
    ]);
    if (!cols.full) radio.add(extraLine);

    // WHAT IT IS's second line goes on with what only it says: its other names and networks, the
    // ones it asks for
    final also = <InlineSpan>[
      for (final s in [...x.ssids, ...x.names])
        if (fresh(s)) TextSpan(text: s, style: _t(C.accent)),
      if (x.probes.isNotEmpty) TextSpan(children: [TextSpan(text: 'LOOKS FOR  ', style: _lab), TextSpan(text: x.probes.join(', '), style: _t(C.accent))]),
    ];
    final what = _cell([_line(top), _line([...under, ...also])]);

    // HEARD BY: each node, in its colour, along one line
    final heard = Wrap(
      spacing: 10,
      runSpacing: 2,
      children: [
        for (final (i, n) in ids.indexed)
          Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Dot(C.hue(m.nodes[n]?.hue, i), size: 6),
              const SizedBox(width: 5),
              Flexible(child: Text(m.nodeName(n), style: _t(C.soft))),
            ],
          ),
      ],
    );

    // SEEN: last (green while here now), then first
    final seen = _cell([
      Row(
        children: [
          Dot(m.now - last < nowS ? C.green : C.faint, size: 6),
          const SizedBox(width: 6),
          Flexible(child: Text(clock(last, date: true), style: T.meta.copyWith(fontSize: 11.5, color: C.text))),
        ],
      ),
      if (x.first > 0 && x.first < last) Text('first ${clock(x.first, date: true)}', style: T.code.copyWith(fontSize: 11)),
    ]);

    // SIGNAL: as the narrow row reads it (the list sorts by it), then how often, and its best
    // or the wardrives it was on
    final more = [
      '${hits}x',
      if (sd == null && wd == null && x.best != null && (best == null || x.best! > best)) 'best ${x.best}',
      if (x.wardrives > 0) '${x.wardrives} wd',
    ].join('  ·  ');
    final signal = Column(
      crossAxisAlignment: CrossAxisAlignment.end,
      children: [
        if (sd != null)
          // a sensed person was heard by no radio: how far from the sensor they were
          Text('${sd.dist?.toStringAsFixed(1) ?? '-'} m', style: T.code.copyWith(color: C.person, fontWeight: FontWeight.w600))
        else
          Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Text('${best ?? '-'} dBm', style: T.code.copyWith(color: C.rssi(best), fontWeight: FontWeight.w600)),
              const SizedBox(width: 4),
              RssiBar(best),
            ],
          ),
        const SizedBox(height: 3),
        Text(more, textAlign: TextAlign.end, style: T.code.copyWith(fontSize: 11)),
      ],
    );

    return z.scaleText(
      context,
      InkWell(
        onTap: onTap,
        onLongPress: onLongPress,
        onSecondaryTap: onLongPress,
        child: Padding(
          padding: EdgeInsets.symmetric(horizontal: 16, vertical: z.padV),
          child: cols.row(
            icon: z.icon,
            lead: IconTile(domIcon(dom, drone: drone), color, size: z.icon, art: sd != null ? senseArt : null),
            cells: cols.full ? [device, what, _cell(radio), _cell([extraLine]), heard, seen, signal] : [device, what, _cell(radio), seen, signal],
          ),
        ),
      ),
    );
  }

  /// A record made from the list's row, for a device the store does not hold in memory.
  static Map<String, dynamic> _recordOf(Map<String, dynamic> r) => {
    'dom': r['dom'],
    'type': r['type'],
    'descr': r['descr'],
    'first': r['first'],
    'last': r['last'],
    'hits': r['hits'],
    'best': r['best'],
    'nodes': {for (final n in (r['nodes'] as List? ?? const [])) '$n': 1},
    'intel': {'sec': ?r['sec'], 'ch': ?r['ch']},
  };
}
