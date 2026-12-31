// The street address of a drone's pilot or of the spot under the drone, looked up when asked: a
// tap on LOOK UP ADDRESS, never by itself (the user, 2026-12-07: "pilot address lookup here?
// possible to have a button for that", "we can pull nearest drone address to and add those to
// logs as well").
//
// What goes out: the one position asked about (the pilot's Remote ID operator location, or the
// drone's), nothing else, to OpenStreetMap's Nominatim (nominatim.openstreetmap.org/reverse), the
// map tiles' own source. Its rules, kept: one request a second at most, the app named in the
// User-Agent, no lookups the user did not ask for, and the data credited to OpenStreetMap (the
// address shows its mark). The answers stay in memory for this run, by position: the same spot
// (within [StreetAddress.nearM]) is not asked again. The drone log keeps the ones found with the
// reports they belong to (drone_log.dart).
import 'dart:async';
import 'dart:convert';
import 'dart:io' show Platform;
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:http/http.dart' as http;

import 'steady.dart';
import 'updater.dart' show appVersion;

enum AddrState { none, pending, found, missing, failed }

/// What is known about the address at one spot.
class Addr {
  const Addr(this.lat, this.lon, this.state, {this.text = '', this.at});
  final double lat, lon;
  final AddrState state;

  /// The address, one line (found), else ''.
  final String text;

  /// When the answer came (none while asking, or never asked).
  final DateTime? at;
}

class StreetAddress extends ChangeNotifier {
  StreetAddress({http.Client? client, DateTime Function()? now, Future<void> Function(Duration)? wait})
    : _client = client ?? http.Client(),
      _now = now ?? timeNow,
      _wait = wait ?? ((d) => Future<void>.delayed(d));

  static StreetAddress I = StreetAddress();

  /// One spot: answers this close are the same address.
  static const nearM = 25.0;

  /// Nominatim's limit: a request a second at most.
  static const gap = Duration(seconds: 1);

  static const host = 'nominatim.openstreetmap.org';

  /// Its credit, wherever an address it gave shows or goes out (its data is ODbL).
  static const credit = '© OpenStreetMap contributors';

  final http.Client _client;
  final DateTime Function() _now;
  final Future<void> Function(Duration) _wait;
  final _known = <Addr>[]; // answers, newest last
  final _asking = <Addr>[]; // asked, not answered yet
  final _last = <String, Addr>{}; // each row's newest answer ([lookup]'s key)
  DateTime? _free; // the next request goes no sooner (each one takes its own second)

  /// The address at ([lat], [lon]): the request out for this spot, its newest answer, or
  /// [AddrState.none] when it has not been asked.
  Addr of(double lat, double lon) {
    for (final a in _asking) {
      if (metresApart(a.lat, a.lon, lat, lon) <= nearM) return a;
    }
    for (final a in _known.reversed) {
      if (metresApart(a.lat, a.lon, lat, lon) <= nearM) return a;
    }
    return Addr(lat, lon, AddrState.none);
  }

  /// The address found at ([lat], [lon]), else ''.
  String foundAt(double lat, double lon) {
    final a = of(lat, lon);
    return a.state == AddrState.found ? a.text : '';
  }

  /// The newest answer asked for under [key] (a drone's pilot, `'<mac>/pilot'`, or the spot under
  /// it, `'<mac>/drone'`), wherever that was: shown as where it was once it has moved on.
  Addr? lastOf(String key) => _last[key];

  /// Asks for the address at ([lat], [lon]), unless this spot has one or is being asked; a
  /// failed one is asked again. Its answer is [key]'s newest.
  Future<Addr> lookup(double lat, double lon, {String? key}) async {
    final had = of(lat, lon);
    if (had.state == AddrState.found || had.state == AddrState.missing) {
      if (key != null) _last[key] = had;
      notifyListeners();
      return had;
    }
    if (had.state == AddrState.pending) return had;
    final ask = Addr(lat, lon, AddrState.pending);
    _asking.add(ask);
    notifyListeners();
    Addr got;
    try {
      final now = _now();
      final at = _free != null && _free!.isAfter(now) ? _free! : now;
      _free = at.add(gap);
      if (at.isAfter(now)) await _wait(at.difference(now));
      final u = Uri.https(host, '/reverse', {
        'format': 'jsonv2',
        'lat': lat.toStringAsFixed(6),
        'lon': lon.toStringAsFixed(6),
        'zoom': '18',
        'addressdetails': '1',
        'layer': 'address',
      });
      final r = await _client.get(u, headers: _headers()).timeout(const Duration(seconds: 12));
      if (r.statusCode != 200) throw http.ClientException('HTTP ${r.statusCode}', u);
      final j = jsonDecode(utf8.decode(r.bodyBytes));
      if (j is! Map) throw http.ClientException('not an object', u);
      final t = j.containsKey('error') ? '' : addressText(j.cast<String, dynamic>());
      got = Addr(lat, lon, t.isEmpty ? AddrState.missing : AddrState.found, text: t, at: _now());
    } catch (_) {
      got = Addr(lat, lon, AddrState.failed, at: _now());
    }
    _asking.remove(ask);
    _known.removeWhere((a) => a.state == AddrState.failed && metresApart(a.lat, a.lon, lat, lon) <= nearM);
    _known.add(got);
    if (_known.length > 200) _known.removeAt(0);
    if (key != null) _last[key] = got;
    notifyListeners();
    return got;
  }

  Map<String, String> _headers() {
    var lang = 'en';
    try {
      lang = PlatformDispatcher.instance.locale.toLanguageTag();
    } catch (_) {}
    return {
      'User-Agent': 'OUI-SPY-Recon/$appVersion (${Platform.operatingSystem}; +https://github.com/colonelpanichacks)',
      'Accept-Language': lang,
    };
  }
}

/// About how far apart two spots are, in metres (close spots: flat is near enough).
double metresApart(double lat1, double lon1, double lat2, double lon2) {
  final dy = (lat2 - lat1) * 110540.0;
  final dx = (lon2 - lon1) * 111320.0 * math.cos((lat1 + lat2) / 2 * math.pi / 180);
  return math.sqrt(dx * dx + dy * dy);
}

/// Where the house number goes first ("12 Main Street"); elsewhere after ("Hauptstraße 12").
const _numberFirst = {'us', 'ca', 'gb', 'ie', 'au', 'nz', 'fr', 'lu', 'za', 'in', 'ph', 'sg', 'my'};

/// One line from a Nominatim reverse answer: the street and number (or the place's name), the
/// town, the state and postcode; the country left off. Nominatim's own full line when the parts
/// say nothing.
@visibleForTesting
String addressText(Map<String, dynamic> j) {
  final a = (j['address'] as Map?)?.cast<String, dynamic>() ?? const <String, dynamic>{};
  String s(String k) => '${a[k] ?? ''}'.trim();
  String first(List<String> ks) => ks.map(s).firstWhere((v) => v.isNotEmpty, orElse: () => '');
  final road = first(['road', 'pedestrian', 'footway', 'path', 'cycleway', 'square']);
  final number = s('house_number');
  final street = road.isEmpty
      ? first(['amenity', 'building', 'leisure', 'tourism', 'shop', 'neighbourhood', 'hamlet'])
      : (number.isEmpty ? road : (_numberFirst.contains(s('country_code').toLowerCase()) ? '$number $road' : '$road $number'));
  final town = first(['city', 'town', 'village', 'hamlet', 'municipality', 'suburb', 'county']);
  final state = s('state');
  final region = [if (state.isNotEmpty && state != town) state, s('postcode')].where((v) => v.isNotEmpty).join(' ');
  final parts = [street, if (town != street) town, region].where((v) => v.isNotEmpty).toList();
  if (parts.isNotEmpty) return parts.join(', ');
  return '${j['display_name'] ?? ''}'.trim();
}
