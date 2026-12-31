// You on a map: where the "you" marker is drawn and where the camera locked on you goes. One way
// for every map, the wardrive map's, which the MAP tab rides too (the user: "the main map needs to
// be just as smooth as the wardreiving one if we are moving", then "why not have it do it the same
// way the wardrive map does"):
//
// - the wardrive's track ([Wardrive.fix]), the one the sightings are placed on: the GPS's own
//   places, in one frame whichever GPS gave each (the user, 2026-12-10: "It's so weird how it plots
//   things not where it shows us on the map"; you followed the phone's GPS while the dots were the
//   Recon's);
// - the phone's own GPS ([Wardrive.phoneLive]) only while that track has said nothing for
//   [_trackQuietS], put in the track's frame;
// - each fix once, into a [MapGlide] that rides from one to the next. The MAP tab handed its glide
//   the Recon's last word again with every build, several a second on a busy mesh: the glide read
//   the same place again as standing still, so the camera stopped dead at each fix and lurched on
//   with the next.
import 'package:latlong2/latlong.dart';

import '../data/steady.dart';
import '../data/wardrive.dart';
import 'map_glide.dart';

class YouFeed {
  YouFeed(this.glide, {this.onFix, this.ask = true, this.maxAgeS, Wardrive? of}) : w = of ?? Wardrive.I;

  /// Where you are drawn, gliding from fix to fix.
  final MapGlide glide;

  /// After each fix it takes ([first]: the first one).
  final void Function(bool first)? onFix;

  /// Whether following the phone's GPS may ask for location (the wardrive map does; the MAP tab
  /// never does: [Wardrive.watchGps]).
  final bool ask;

  /// A fix older than this (s, by its own time) is not taken: the MAP tab has your Recon's own
  /// word to go by instead. Null: any (the wardrive map: the last fix is all it has).
  final double? maxAgeS;

  /// The wardrive whose track it rides (a test's own; everywhere else the app's one).
  final Wardrive w;
  bool _on = false;
  WdFix? _seen;
  double _seenTs = 0; // the fix's own time (s)

  static double get _nowS => clockNow();

  /// The fix it took last (null before any).
  WdFix? get fix => _seen;

  /// It took a fix made within the last [s] seconds.
  bool freshWithin(double s) => _seen != null && (_nowS - _seenTs).abs() < s;

  bool _old(double ts) => maxAgeS != null && _nowS - ts > maxAgeS!;

  bool get on => _on;

  /// Follows the phone's GPS and the wardrive's fixes, and takes the newest at once.
  void start() {
    if (_on) return;
    _on = true;
    w.watchGps(true, ask: ask);
    w.addListener(_onWd);
    w.phoneLive.addListener(_onPhone);
    _onWd();
  }

  void stop() {
    if (!_on) return;
    _on = false;
    w.removeListener(_onWd);
    w.phoneLive.removeListener(_onPhone);
    w.watchGps(false);
  }

  /// The track quiet this long (s): the phone's own GPS stands in.
  static const _trackQuietS = 3.0;

  /// The wardrive's fix changed: taken (it is where the sightings go).
  void _onWd() {
    final f = w.fix;
    if (f == null || identical(f, _seen) || _old(w.fixTs)) return;
    // A corrected head-unit clock can put the old marker in the future.
    if (_seenTs > w.fixTs && _seenTs <= _nowS + 1) return;
    _take(f, w.fixTs);
  }

  /// The phone's own GPS: only while the track is quiet, in the track's frame.
  void _onPhone() {
    final f = w.phoneLive.value;
    if (f == null || _old(w.phoneLiveTs) || !Wardrive.phoneAllowed()) return; // the Recon on its own GPS only
    if (w.fix != null && (_nowS - w.fixTs).abs() < _trackQuietS) return;
    _take(w.inFrame(f, board: false), w.phoneLiveTs);
  }

  void _take(WdFix f, double ts) {
    final first = _seen == null;
    _seen = f;
    _seenTs = ts;
    glide.to(LatLng(f.lat, f.lon), mps: f.mps, crs: f.crs, ageS: glide.now() / 1000 - ts);
    onFix?.call(first);
  }
}
