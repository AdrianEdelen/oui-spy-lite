// What a car's map shows for as long as a page about one thing is open beside it: that thing's
// place, ringed, with a line to it from you; or another wardrive, whole.
import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';

import '../theme.dart';
import 'car_lines.dart' show lineLayer;
import 'wd_flag.dart' show RedLabel, RedLabels;

class WdMapAbout {
  const WdMapAbout({this.free = false, this.at, this.name = '', this.color = C.hot, this.run});

  /// Let go of you for as long as this is so: the lock itself stays as it is set.
  final bool free;

  /// Where the thing is: the map goes as far out as it takes to have it in view, you in the middle.
  final LatLng? at;
  final String name;
  final Color color;

  /// Another wardrive, all of it in view.
  final String? run;

  static const nothing = WdMapAbout();

  /// About the same thing still, wherever it is now.
  bool sameThing(WdMapAbout o) => name == o.name && run == o.run && (at == null) == (o.at == null);

  bool same(WdMapAbout o) => free == o.free && at == o.at && name == o.name && color == o.color && run == o.run;

  /// The corners of what has to be in view; null: nothing in particular.
  List<LatLng>? get box => at != null ? [at!] : null;

  /// The map is let go of you.
  bool get lets => free || run != null;

  /// How far out the map goes is for this to say.
  bool get frames => at != null || run != null;

  /// What is drawn of it, over the map's own.
  List<Widget> layers({required bool names}) => [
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

  /// The way there from [me], where you are drawn at this moment.
  Widget? way(BuildContext onMap, LatLng me) {
    final p = at;
    if (p == null) return null;
    return lineLayer([
      Polyline(points: [me, p], color: color.withValues(alpha: 0.8), strokeWidth: 4),
    ]);
  }
}
