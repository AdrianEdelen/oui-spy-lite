import 'dart:io';
import 'dart:convert';
import 'package:path_provider/path_provider.dart';

// Aircraft coordinates live outside the wardriver's GPS track and WiGLE exports.
class AirLog {
  static Future<void> _writes = Future.value();
  static Future<Directory> _dir(bool marine) async => Directory(
    '${(await getApplicationSupportDirectory()).path}/${marine ? 'vessels' : 'aircraft'}',
  );
  static String _key(String id) => base64Url.encode(utf8.encode(id));
  static const header =
      'UTC,ICAO,Callsign,Category,Operator,Latitude,Longitude,Altitude_ft,Speed_kt,Track_deg,Emergency\n';
  static String heading(bool marine) =>
      marine ? header.replaceFirst('ICAO,Callsign', 'MMSI,Name') : header;
  static Future<List<(String, DateTime, int)>> entries(bool marine) async {
    await _writes;
    final dir = await _dir(marine);
    final result = <(String, DateTime, int)>[];
    if (await dir.exists()) {
      await for (final f in dir.list()) {
        if (f is! File || !f.path.endsWith('.csv')) continue;
        final stat = await f.stat();
        try {
          result.add((
            utf8.decode(
              base64Url.decode(f.uri.pathSegments.last.split('.').first),
            ),
            stat.modified,
            stat.size,
          ));
        } on FormatException {
          continue;
        }
      }
    }
    result.sort((a, b) => b.$2.compareTo(a.$2));
    return result;
  }

  // Limit a preview to the tail, even on a multi-day drive.
  static Future<List<List<String>>> recent(String id, bool marine) async {
    await _writes;
    final dir = await _dir(marine);
    final file = File('${dir.path}/${_key(id)}.csv');
    final length = await file.length();
    final start = (length - 65536).clamp(0, length);
    final bytes = await file
        .openRead(start, length)
        .fold<List<int>>([], (a, b) => a..addAll(b));
    final rows = const LineSplitter().convert(
      utf8.decode(bytes, allowMalformed: true),
    );
    return rows
        .skip(1)
        .toList()
        .reversed
        .map((r) => r.split(','))
        .where((r) => r.length == 11)
        .take(100)
        .toList();
  }

  static String? error;
  static void append(String session, String lines, {bool marine = false}) {
    _writes = _writes
        .then((_) async {
          final dir = await _dir(marine);
          await dir.create(recursive: true);
          final file = File('${dir.path}/${_key(session)}.csv');
          await file.writeAsString(
            (await file.exists() ? '' : heading(marine)) + lines,
            mode: FileMode.append,
          );
          error = null;
        })
        .catchError((Object e) {
          error = e.toString();
        });
  }

  static void clear(String? id) {
    _writes = _writes
        .then((_) async {
          for (final marine in [false, true]) {
            final dir = await _dir(marine);
            final FileSystemEntity path = id == null
                ? dir
                : File('${dir.path}/${_key(id)}.csv');
            if (await path.exists()) await path.delete(recursive: true);
          }
        })
        .catchError((Object e) {
          error = e.toString();
        });
  }

  static Future<String> export(String? session, {bool marine = false}) async {
    await _writes;
    final dir = await _dir(marine);
    final files = await dir.exists()
        ? await dir
              .list()
              .where(
                (f) =>
                    f is File &&
                    f.path.endsWith('.csv') &&
                    (session == null ||
                        f.path == '${dir.path}/${_key(session)}.csv'),
              )
              .toList()
        : <FileSystemEntity>[];
    if (files.isEmpty) {
      throw StateError(marine ? 'No vessels logged' : 'No aircraft logged');
    }
    final out = File(
      '${(await getTemporaryDirectory()).path}/${marine ? 'ais' : 'adsb'}-${DateTime.now().millisecondsSinceEpoch}.csv',
    );
    final sink = out.openWrite()..write(heading(marine));
    try {
      for (final f in files) {
        await sink.addStream(File(f.path).openRead(heading(marine).length));
      }
    } finally {
      await sink.close();
    }
    return out.path;
  }
}
