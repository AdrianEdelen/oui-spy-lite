import 'dart:typed_data';
import 'dart:convert';
import 'dart:io';
import 'pluto_air.dart';

/// Approximate the area to a tenth of a degree before sending anything.
Uri trafficUrl(bool marine, double lat, double lon) {
  final y = double.parse(lat.toStringAsFixed(1)),
      x = double.parse(lon.toStringAsFixed(1));
  if (!marine) return Uri.https('api.adsb.lol', '/v2/lat/$y/lon/$x/dist/50');
  return Uri.https(
    'www.aisfriends.com',
    '/api/public/v1/vessels/bounding-box',
    {
      'lat_min': (y - .7).clamp(-90, 90).toStringAsFixed(1),
      'lat_max': (y + .7).clamp(-90, 90).toStringAsFixed(1),
      'lon_min': (x - 1).clamp(-180, 180).toStringAsFixed(1),
      'lon_max': (x + 1).clamp(-180, 180).toStringAsFixed(1),
      'format': 'json',
      'from': '5',
    },
  );
}

Future<AirTraffic> fetchTraffic(
  bool marine,
  double lat,
  double lon,
  String token,
) async {
  final client = HttpClient()..connectionTimeout = const Duration(seconds: 8);
  try {
    final req = await client.getUrl(trafficUrl(marine, lat, lon));
    req.followRedirects = false;
    req.headers.set(HttpHeaders.acceptHeader, 'application/json');
    if (marine) {
      req.headers.set(HttpHeaders.authorizationHeader, 'Bearer $token');
    }
    final res = await req.close().timeout(const Duration(seconds: 10));
    if (res.statusCode != 200) {
      throw HttpException('Feed returned HTTP ${res.statusCode}');
    }
    final bytes = BytesBuilder(copy: false);
    await for (final part in res.timeout(const Duration(seconds: 8))) {
      if (bytes.length + part.length > 3000000) throw const FormatException();
      bytes.add(part);
    }
    return parseTraffic(
      jsonDecode(utf8.decode(bytes.takeBytes())),
      marine,
      DateTime.now().millisecondsSinceEpoch,
    );
  } finally {
    client.close(force: true);
  }
}

AirTraffic parseTraffic(dynamic data, bool marine, int ms) {
  final rows = data is List
      ? data
      : marine
      ? data['items'] ?? data['data'] ?? data['vessels']
      : data['ac'];
  if (rows is! List) throw const FormatException();
  final t = AirTraffic();
  for (final row in rows.whereType<Map>()) {
    final id = (row[marine ? 'mmsi' : 'hex'] ?? '').toString().toUpperCase();
    if (!(marine ? RegExp(r'^[0-9]{9}$') : RegExp(r'^[0-9A-F]{6}$')).hasMatch(
      id,
    )) {
      continue;
    }
    double? number(String key) => double.tryParse('${row[key]}');
    final lat = number(marine ? 'latitude' : 'lat'),
        lon = number(marine ? 'longitude' : 'lon');
    if (lat == null ||
        lon == null ||
        !lat.isFinite ||
        !lon.isFinite ||
        lat.abs() > 90 ||
        lon.abs() > 180) {
      continue;
    }
    final age = marine
        ? ms / 1000 - (number('epoch_timestamp') ?? ms / 1000)
        : number('seen_pos') ?? number('seen') ?? 0;
    if (!age.isFinite || age > (marine ? 300 : 30)) continue;
    final v = AirContact(id)
      ..latitude = lat
      ..longitude = lon
      ..positionAt = ms - (age.clamp(0, 300) * 1000).round()
      ..messages = 1;
    v.seen = v.positionAt;
    v.callsign = (row[marine ? 'name' : 'flight'] ?? '')
        .toString()
        .replaceAll(RegExp(r'[^a-zA-Z0-9 ._/-]'), '')
        .trim();
    v.category = marine
        ? (row['type'] ?? 'Vessel').toString().replaceAll(
            RegExp('[^a-zA-Z0-9 /]'),
            '',
          )
        : const {
                'A1': 'Light',
                'A2': 'Small',
                'A3': 'Large',
                'A4': 'High vortex',
                'A5': 'Heavy',
                'A6': 'High performance',
                'A7': 'Helicopter',
              }[row['category']] ??
              'Unknown';
    int? rounded(String k) {
      final x = number(k);
      return x != null && x.isFinite ? x.round() : null;
    }

    v.altitude = rounded('alt_baro');
    v.speed = rounded(marine ? 'speed_over_ground' : 'gs');
    v.track = rounded(marine ? 'course_over_ground' : 'track');
    t.contacts[id] = v;
    t.frames++;
    if (t.contacts.length >= 512) break;
  }
  return t;
}
