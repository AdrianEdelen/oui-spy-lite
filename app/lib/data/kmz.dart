// KMZ, and the ZIP it is: written here, no package. Each file is deflated with dart:io's
// raw DEFLATE (stored when that saves nothing), its CRC-32 worked out here, names in UTF-8.
// A KMZ is a ZIP whose first file is doc.kml: Google Earth, ATAK, QGIS and Google My Maps
// open it. Also the KML pieces the exports share: escaping, colors, the placemarks' styles.
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';
import 'steady.dart';

final Uint32List _crcTable = () {
  final t = Uint32List(256);
  for (var n = 0; n < 256; n++) {
    var c = n;
    for (var k = 0; k < 8; k++) {
      c = (c & 1) != 0 ? 0xEDB88320 ^ (c >> 1) : c >> 1;
    }
    t[n] = c;
  }
  return t;
}();

/// The CRC-32 of [data] (ZIP's, IEEE 802.3), carried on from [crc] for a file in pieces.
int crc32(List<int> data, [int crc = 0]) {
  var c = crc ^ 0xFFFFFFFF;
  for (final b in data) {
    c = _crcTable[(c ^ b) & 0xFF] ^ (c >> 8);
  }
  return (c ^ 0xFFFFFFFF) & 0xFFFFFFFF;
}

/// A ZIP archive of [files] (name, bytes), in that order, dated [at] (local time, as ZIP
/// keeps it; now by default). Under 4 GB and 65,535 files (no ZIP64).
Uint8List zipFiles(List<(String, List<int>)> files, {DateTime? at}) {
  final t = at ?? timeNow();
  final dosTime = (t.hour << 11) | (t.minute << 5) | (t.second ~/ 2);
  final dosDate = ((t.year - 1980).clamp(0, 127) << 9) | (t.month << 5) | t.day;
  final out = BytesBuilder(copy: false), dir = BytesBuilder(copy: false);
  var offset = 0;
  for (final (name, data) in files) {
    final nameB = utf8.encode(name);
    final raw = data is Uint8List ? data : Uint8List.fromList(data);
    final packed = ZLibCodec(raw: true, level: 6).encode(raw);
    final stored = packed.length >= raw.length;
    final body = stored ? raw : packed;
    final crc = crc32(raw);
    final method = stored ? 0 : 8;
    final local = ByteData(30)
      ..setUint32(0, 0x04034b50, Endian.little) // local file header
      ..setUint16(4, 20, Endian.little) // version needed: 2.0 (deflate)
      ..setUint16(6, 0x0800, Endian.little) // the name is UTF-8
      ..setUint16(8, method, Endian.little)
      ..setUint16(10, dosTime, Endian.little)
      ..setUint16(12, dosDate, Endian.little)
      ..setUint32(14, crc, Endian.little)
      ..setUint32(18, body.length, Endian.little)
      ..setUint32(22, raw.length, Endian.little)
      ..setUint16(26, nameB.length, Endian.little)
      ..setUint16(28, 0, Endian.little);
    out
      ..add(local.buffer.asUint8List())
      ..add(nameB)
      ..add(body);
    final cd = ByteData(46)
      ..setUint32(0, 0x02014b50, Endian.little) // central directory entry
      ..setUint16(4, 20, Endian.little) // made by: 2.0, MS-DOS attributes
      ..setUint16(6, 20, Endian.little)
      ..setUint16(8, 0x0800, Endian.little)
      ..setUint16(10, method, Endian.little)
      ..setUint16(12, dosTime, Endian.little)
      ..setUint16(14, dosDate, Endian.little)
      ..setUint32(16, crc, Endian.little)
      ..setUint32(20, body.length, Endian.little)
      ..setUint32(24, raw.length, Endian.little)
      ..setUint16(28, nameB.length, Endian.little)
      ..setUint16(30, 0, Endian.little) // extra
      ..setUint16(32, 0, Endian.little) // comment
      ..setUint16(34, 0, Endian.little) // disk
      ..setUint16(36, 0, Endian.little) // internal attributes
      ..setUint32(38, 0, Endian.little) // external attributes
      ..setUint32(42, offset, Endian.little);
    dir
      ..add(cd.buffer.asUint8List())
      ..add(nameB);
    offset += 30 + nameB.length + body.length;
  }
  final cdBytes = dir.takeBytes();
  final end = ByteData(22)
    ..setUint32(0, 0x06054b50, Endian.little) // end of central directory
    ..setUint16(4, 0, Endian.little)
    ..setUint16(6, 0, Endian.little)
    ..setUint16(8, files.length, Endian.little)
    ..setUint16(10, files.length, Endian.little)
    ..setUint32(12, cdBytes.length, Endian.little)
    ..setUint32(16, offset, Endian.little)
    ..setUint16(20, 0, Endian.little);
  out
    ..add(cdBytes)
    ..add(end.buffer.asUint8List());
  return out.takeBytes();
}

/// A KMZ: [kml] as doc.kml, then any [extra] files (icons the KML names by path).
Uint8List kmz(String kml, {List<(String, List<int>)> extra = const [], DateTime? at}) => zipFiles([('doc.kml', utf8.encode(kml)), ...extra], at: at);

// ------------------------------------------------------------------ KML pieces

/// Text for KML (XML 1.0): & < > " ' escaped, the control characters XML has no room for
/// dropped (tab, line feed and carriage return kept).
String kmlEsc(Object? v) {
  final s = '${v ?? ''}';
  final b = StringBuffer();
  for (final r in s.runes) {
    if (r == 0x26) {
      b.write('&amp;');
    } else if (r == 0x3c) {
      b.write('&lt;');
    } else if (r == 0x3e) {
      b.write('&gt;');
    } else if (r == 0x22) {
      b.write('&quot;');
    } else if (r == 0x27) {
      b.write('&apos;');
    } else if (r < 0x20 && r != 0x09 && r != 0x0a && r != 0x0d) {
      continue;
    } else if (r == 0xfffe || r == 0xffff || (r >= 0xd800 && r <= 0xdfff)) {
      continue;
    } else {
      b.writeCharCode(r);
    }
  }
  return b.toString();
}

/// An ARGB color (0xAARRGGBB) as KML writes one: aabbggrr in hex.
String kmlColor(int argb, {int? alpha}) {
  final a = alpha ?? (argb >> 24) & 0xFF, r = (argb >> 16) & 0xFF, g = (argb >> 8) & 0xFF, bl = argb & 0xFF;
  String h(int v) => v.toRadixString(16).padLeft(2, '0');
  return '${h(a)}${h(bl)}${h(g)}${h(r)}';
}

/// A coordinate in KML (lon,lat[,alt]): 7 decimals, about a centimetre.
String kmlCoord(double lat, double lon, [double? alt]) => '${lon.toStringAsFixed(7)},${lat.toStringAsFixed(7)}${alt == null ? '' : ',${alt.toStringAsFixed(1)}'}';

/// A UTC time as KML's `when` and `TimeStamp` take it.
String kmlTime(num ts) => DateTime.fromMillisecondsSinceEpoch((ts * 1000).round(), isUtc: true).toIso8601String().replaceFirst(RegExp(r'\.\d+Z$'), 'Z');

/// The head of a KML document named [name] (close it with [kmlFoot]).
String kmlHead(String name, {String description = ''}) =>
    '<?xml version="1.0" encoding="UTF-8"?>\n'
    '<kml xmlns="http://www.opengis.net/kml/2.2" xmlns:gx="http://www.google.com/kml/ext/2.2"><Document>\n'
    '<name>${kmlEsc(name)}</name>\n'
    '${description.isEmpty ? '' : '<description>${kmlEsc(description)}</description>\n'}';

const kmlFoot = '</Document></kml>\n';

/// A point style [id]: a dot of [argb] (Google Earth's round pushpin, tinted), its label in
/// the same color.
String kmlDotStyle(String id, int argb, {double scale = 0.8}) =>
    '<Style id="${kmlEsc(id)}"><IconStyle><color>${kmlColor(argb)}</color><scale>$scale</scale>'
    '<Icon><href>http://maps.google.com/mapfiles/kml/shapes/shaded_dot.png</href></Icon></IconStyle>'
    '<LabelStyle><color>${kmlColor(argb)}</color><scale>0.7</scale></LabelStyle></Style>\n';

/// A line style [id] of [argb], [width] pixels.
String kmlLineStyle(String id, int argb, {double width = 3}) => '<Style id="${kmlEsc(id)}"><LineStyle><color>${kmlColor(argb)}</color><width>$width</width></LineStyle></Style>\n';

/// A description table: one row a field, the empty ones left out.
String kmlTable(List<(String, Object?)> rows) {
  final b = StringBuffer('<![CDATA[<table>');
  for (final (k, v) in rows) {
    final s = '${v ?? ''}';
    if (s.isEmpty) continue;
    b.write('<tr><td><b>${_html(k)}</b></td><td>${_html(s)}</td></tr>');
  }
  b.write('</table>]]>');
  return b.toString();
}

/// Text inside the CDATA table: HTML-escaped, never closing the CDATA early, without the
/// control characters XML has no room for.
String _html(String s) => s
    .replaceAll(RegExp('[\x00-\x08\x0b\x0c\x0e-\x1f\ufffe\uffff]'), '')
    .replaceAll('&', '&amp;')
    .replaceAll('<', '&lt;')
    .replaceAll('>', '&gt;')
    .replaceAll(']]>', ']]&gt;');
