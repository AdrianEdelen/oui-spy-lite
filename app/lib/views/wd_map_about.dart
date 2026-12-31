// What a car's map shows for as long as a page about one thing is open beside it (auto/auto_desk.dart): that thing's
// place, ringed, with a line to it from you; a hunt's own map in place of the drive's; or another wardrive, whole.
import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';

import '../data/fox_hunt.dart' show FoxScene;
import '../theme.dart';
import 'car_lines.dart' show lineLayer;
import 'fox_heat.dart' show FoxHeatLayer;
import 'fox_map.dart' show foxExtent, foxGoArrow, foxGoBearing, foxLayers;
import 'wd_flag.dart' show RedLabel, RedLabels;

class WdMapAbout {
  const WdMapAbout({this.free = false, this.at, this.name = '', this.color = C.hot, this.run, this.hunt});

  /// Let go of you for as long as this is so: the lock itself stays as it is set.
  final bool free;

  /// Where the thing is: the map goes as far out as it takes to have it in view, you in the middle.
  final LatLng? at;
  final String name;
  final Color color;

  /// Another wardrive, all of it in view.
  final String? run;

  /// A hunt: its walk, its marks and you alone, as the foxhunt map has them.
  final FoxScene? hunt;

  static const nothing = WdMapAbout();

  /// About the same thing still, wherever it is now.
  bool sameThing(WdMapAbout o) => name == o.name && run == o.run && (at == null) == (o.at == null) && (hunt == null) == (o.hunt == null);

  bool same(WdMapAbout o) => free == o.free && at == o.at && name == o.name && color == o.color && run == o.run && identical(hunt, o.hunt);

  /// The corners of what has to be in view; null: nothing in particular.
  List<LatLng>? get box {
    if (at != null) return [at!];
    final l = hunt == null ? const <LatLng>[] : foxExtent(hunt!);
    return l.isEmpty ? null : l;
  }

  /// The map is let go of you.
  bool get lets => free || run != null;

  /// How far out the map goes is for this to say.
  bool get frames => at != null || hunt != null || run != null;

  /// What is drawn of it, over the map's own.
  List<Widget> layers({required bool names}) => [
    if (hunt case final h?) ...[if (h.pts.isNotEmpty || h.spins.isNotEmpty) FoxHeatLayer(h), ...foxLayers(h, say: (_) {})],
    if (at case final p?) ...[
      MarkerLayer(
        rotate: true,
        markers: [
          Marker(
            point: p,
            width: 56,
            height: 56,
            child: IgnorePointer(
              child: DecoratedBox(
                decoration: BoxDecoration(shape: BoxShape.circle, border: Border.all(color: color, width: 4), color: color.withValues(alpha: 0.12)),
              ),
            ),
          ),
        ],
      ),
      if (names && name.isNotEmpty) RedLabels(<RedLabel>[(point: p, text: name, onTap: null, color: color)]),
    ],
  ];

  /// The way there from [me], where you are drawn at this moment: a line; on a hunt, after a spin, its arrow.
  Widget? way(BuildContext onMap, LatLng me) {
    if (at case final p?) {
      return lineLayer([
        Polyline(points: [me, p], color: color.withValues(alpha: 0.8), strokeWidth: 4),
      ]);
    }
    final go = hunt == null ? null : foxGoBearing(hunt!);
    return go == null ? null : lineLayer(foxGoArrow(me, go, MapCamera.of(onMap)));
  }
}
