// The hunt strip's meter (views/fox_strip.dart): from the target's readings (fox_hunt.dart
// FoxHunt.meterReads: Foxhunter's RSSI and FOX lines, any hunt's walk, a second at a time), the
// signal now, the strongest so far, and which way it is going: the last few seconds' mean against
// the seconds before them, called only when the change is bigger than its readings' own scatter
// says it could be by chance (a Bluetooth signal swings by several dB from one reading to the next
// with the hunter standing still). A probe hunt's readings come in bursts (a phone probes every so
// often): its meter holds the last one between them, with its age, rather than dropping to
// nothing; what beats with the signal (Buzz) beats only while a reading is fresh.
import 'dart:math' as math;

/// A reading this old (s) or older is not the signal now: the meter says nothing is heard.
const foxLiveS = 6.0;

/// The trend's windows: the last [foxTrendRecentS] of readings against the [foxTrendPriorS]
/// before them (s), and the change it takes (dB) to call it.
const foxTrendRecentS = 5.0, foxTrendPriorS = 10.0, foxTrendDb = 3.0;

/// Which way the signal is going.
enum FoxTrend {
  /// Stronger: walking toward it.
  rising,

  /// Weaker: walking away.
  falling,

  /// Neither, by more than its readings scatter.
  steady,

  /// Too few readings lately to say.
  unknown,
}

/// What the meter reads out: the signal ([dbm], heard [ago] s before; null with nothing within
/// [foxLiveS], or within the hold a probe hunt keeps its last reading for), the strongest of the
/// hunt so far ([best], null before any), and [trend].
class FoxMeterRead {
  const FoxMeterRead({this.dbm, this.ago = 0, this.best, this.trend = FoxTrend.unknown});
  final double? dbm, best;
  final double ago;
  final FoxTrend trend;

  /// The reading is the signal now: under [foxLiveS] old.
  bool get fresh => dbm != null && ago < foxLiveS;

  /// The reading is the last one held (a probe hunt's, between its bursts): older than
  /// [foxLiveS], its age shown with it.
  bool get held => dbm != null && ago >= foxLiveS;

  /// The signal now, for what beats with it (Buzz): null while only a held reading is shown.
  double? get live => fresh ? dbm : null;

  /// The same on the strip: the signals to the dB, and a held reading's age as it is shown.
  bool sameAs(FoxMeterRead o) =>
      dbm?.round() == o.dbm?.round() && best?.round() == o.best?.round() && trend == o.trend && held == o.held && (!held || foxAgeText(ago) == foxAgeText(o.ago));
}

/// An age (s) in a few letters: "14s", "3m", "1h", "2d".
String foxAgeText(double s) {
  final v = s.isFinite ? math.max(0, s.floor()) : 0;
  if (v < 60) return '${v}s';
  if (v < 3600) return '${v ~/ 60}m';
  if (v < 86400) return '${v ~/ 3600}h';
  return '${v ~/ 86400}d';
}

/// Which way the signal goes in [reads] ((s, dBm), oldest first) as of [now]: the mean of the last
/// [foxTrendRecentS] of them (back from the newest) against the mean of the [foxTrendPriorS] before,
/// [foxTrendDb] or more apart and twice the standard error of the difference (the readings' own
/// scatter) or more. Unknown with the newest older than [foxLiveS], or fewer than two readings in
/// either window.
FoxTrend foxTrend(List<(double, double)> reads, {required double now}) {
  if (reads.isEmpty) return FoxTrend.unknown;
  final newest = reads.last.$1;
  if (now - newest >= foxLiveS) return FoxTrend.unknown;
  final cut = newest - foxTrendRecentS, from = cut - foxTrendPriorS;
  final recent = <double>[], prior = <double>[];
  for (var i = reads.length - 1; i >= 0; i--) {
    final (ts, v) = reads[i];
    if (ts <= from) break;
    (ts > cut ? recent : prior).add(v);
  }
  if (recent.length < 2 || prior.length < 2) return FoxTrend.unknown;
  double mean(List<double> v) => v.reduce((a, b) => a + b) / v.length;
  double varOf(List<double> v, double m) => v.map((x) => (x - m) * (x - m)).reduce((a, b) => a + b) / (v.length - 1);
  final mr = mean(recent), mp = mean(prior);
  final d = mr - mp;
  final se = math.sqrt(varOf(recent, mr) / recent.length + varOf(prior, mp) / prior.length);
  if (d.abs() < foxTrendDb || d.abs() < 2 * se) return FoxTrend.steady;
  return d > 0 ? FoxTrend.rising : FoxTrend.falling;
}

/// The meter from [reads] ((s, dBm), oldest first) as of [now]: the newest reading while it is
/// under [holdS] old ([foxLiveS] unless a probe hunt's bursts hold it longer), the strongest of
/// them or [best] (the hunt's own, from its walk: the loudest of each second), and the trend
/// ([foxTrend]).
FoxMeterRead foxMeter(List<(double, double)> reads, {required double now, double? best, double holdS = foxLiveS}) {
  var b = best;
  for (final (_, v) in reads) {
    if (b == null || v > b) b = v;
  }
  if (reads.isEmpty) return FoxMeterRead(best: b);
  final (ts, v) = reads.last;
  final ago = math.max(0.0, now - ts);
  return FoxMeterRead(dbm: ago < math.max(holdS, foxLiveS) ? v : null, ago: ago, best: b, trend: foxTrend(reads, now: now));
}
