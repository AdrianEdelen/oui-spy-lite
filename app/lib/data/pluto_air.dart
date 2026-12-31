import 'dart:math' as math;
import 'dart:typed_data';

/// DF17 only. Parity is verified by the USB worker before records reach here.
/// Bit numbers follow the one-based Mode S specification.
class AirContact {
  AirContact(this.icao);
  final String icao;
  String callsign = '';
  static const types = [
    'Unknown',
    'Light',
    'Small',
    'Large',
    'High vortex',
    'Heavy',
    'High performance',
    'Helicopter',
  ];
  String category = 'Unknown', emergency = '';
  int emergencyAt = 0;
  String get label => callsign.isEmpty ? icao : callsign;
  int? altitude, speed, track, vertical;
  double? latitude, longitude;
  int seen = 0, messages = 0, positionAt = 0;
  final _pair = <(int, double, double)?>[null, null];

  static int _zones(double lat) {
    if (lat.abs() > 87) return 1;
    if (lat.abs() == 87) return 2;
    final c = math.cos(lat * math.pi / 180);
    return (2 * math.pi / math.acos(1 - (1 - math.cos(math.pi / 30)) / (c * c)))
        .floor();
  }

  void _position(int odd, double y, double x, int now) {
    _pair[odd] = (now, y, x);
    final a = _pair[0], b = _pair[1];
    if (a == null || b == null || (a.$1 - b.$1).abs() > 10000) {
      // Local CPR uses only this aircraft's recent decoded position, never
      // the phone or map center. See mode-s.org, Airborne Position, § local CPR.
      final lat = latitude, lon = longitude;
      if (lat == null ||
          lon == null ||
          now < positionAt ||
          now - positionAt > 30000) {
        return;
      }
      final dy = 360 / (60 - odd);
      final nextLat = dy * ((lat / dy - y).round() + y);
      if (nextLat.abs() > 90) return;
      final dx = 360 / math.max(1, _zones(nextLat) - odd);
      final nextLon = dx * ((lon / dx - x).round() + x);
      final north = nextLat - lat,
          east = (nextLon - lon) * math.cos(lat * math.pi / 180);
      // Reject implausible jumps, including an ambiguous cell near the poles.
      final limit = (1 + (now - positionAt) * 0.0006) / 111;
      if (north * north + east * east > limit * limit) return;
      latitude = nextLat;
      longitude = (nextLon + 180) % 360 - 180;
      positionAt = now;
      return;
    }
    final j = (59 * a.$2 - 60 * b.$2 + .5).floor();
    double lat(int n, double v) {
      final d = 360 / n * (j % n + v);
      return d >= 270 ? d - 360 : d;
    }

    final evenLat = lat(60, a.$2), oddLat = lat(59, b.$2);
    final nl = _zones(evenLat);
    if (evenLat.abs() > 90 || oddLat.abs() > 90 || nl != _zones(oddLat)) return;
    final m = (a.$3 * (nl - 1) - b.$3 * nl + .5).floor();
    final ni = math.max(1, nl - odd);
    final lon = 360 / ni * ((m % ni) + x);
    latitude = odd == 1 ? oddLat : evenLat;
    longitude = lon >= 180 ? lon - 360 : lon;
    positionAt = now;
  }

  void update(Uint8List packet, int now) {
    int bits(int first, int count) {
      int value = 0;
      for (int i = first - 1; i < first - 1 + count; i++) {
        value = (value << 1) | ((packet[i >> 3] >> (7 - (i & 7))) & 1);
      }
      return value;
    }

    seen = now;
    messages++;
    final type = bits(33, 5);
    if (type >= 1 && type <= 4) {
      category = type == 4 ? types[bits(38, 3)] : 'Unknown';
      final name = StringBuffer();
      for (int i = 0; i < 8; i++) {
        final v = bits(41 + i * 6, 6);
        if (v >= 1 && v <= 26) {
          name.writeCharCode(v + 64);
        } else if (v == 32 || (v >= 48 && v <= 57)) {
          name.writeCharCode(v);
        }
      }
      if (name.toString().trim().isNotEmpty) callsign = name.toString().trim();
    } else if ((type >= 9 && type <= 18) || (type >= 20 && type <= 22)) {
      final raw = bits(41, 12);
      if (type >= 20) {
        altitude = (raw / 0.3048).round();
      } else if (raw & 16 != 0) {
        altitude = (((raw >> 5) << 4) | (raw & 15)) * 25 - 1000;
      }
      _position(bits(54, 1), bits(55, 17) / 131072, bits(72, 17) / 131072, now);
    } else if (type == 28 && bits(38, 3) == 1) {
      emergency = const [
        '',
        'General emergency',
        'Medical',
        'Minimum fuel',
        'Radio failure',
        'Unlawful interference reported',
        'Downed aircraft',
        '',
      ][bits(41, 3)];
      emergencyAt = now;
    } else if (type == 19) {
      final subtype = bits(38, 3);
      final x = bits(47, 10), y = bits(58, 10);
      if ((subtype == 1 || subtype == 2) && x != 0 && y != 0) {
        final east = (x - 1) * (bits(46, 1) == 0 ? 1 : -1);
        final north = (y - 1) * (bits(57, 1) == 0 ? 1 : -1);
        speed =
            (math.sqrt(east * east + north * north) * (subtype == 2 ? 4 : 1))
                .round();
        track = (math.atan2(east, north) * 180 / math.pi).round() % 360;
      }
      final v = bits(70, 9);
      if (v != 0) vertical = (v - 1) * 64 * (bits(69, 1) == 0 ? 1 : -1);
    }
  }
}

class AirTraffic {
  final contacts = <String, AirContact>{};
  int frames = 0;
  void ingest(Uint8List bytes, int now) {
    contacts.removeWhere((_, c) => now - c.seen >= 60000);
    for (int i = 0; i + 14 <= bytes.length; i += 14) {
      final p = Uint8List.sublistView(bytes, i, i + 14);
      if (p[0] >> 3 != 17) continue;
      final id = ((p[1] << 16) | (p[2] << 8) | p[3])
          .toRadixString(16)
          .padLeft(6, '0')
          .toUpperCase();
      if (id == '000000' || id == 'FFFFFF') continue;
      final c = contacts.remove(id) ?? AirContact(id);
      c.update(p, now);
      contacts[id] = c;
      if (contacts.length > 256) contacts.remove(contacts.keys.first);
      frames++;
    }
  }
}
