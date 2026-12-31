// Wardriven devices on a map: their dots grow as you zoom in close, and a tap opens the one
// under the finger, with a finger's width to spare, more as the dots grow.
import 'package:flutter/widgets.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/views/wardrive_view.dart';

WdDevice dev(String mac, double lat, double lon) => WdDevice(mac, 'wifi')
  ..lat = lat
  ..lon = lon;

MapCamera cam(double zoom) =>
    MapCamera(crs: const Epsg3857(), center: const LatLng(35.6, -82.5), zoom: zoom, rotation: 0, nonRotatedSize: const Size(400, 800));

void main() {
  test('dots are small zoomed out and grow zoomed in close', () {
    expect(wdDotRadius(12), 3.5);
    expect(wdDotRadius(15), 3.5);
    expect(wdDotRadius(18), closeTo(8, 0.01));
    expect(wdDotRadius(20), closeTo(11, 0.01));
    expect(wdDotRadius(22), 12);
    expect(wdHitPx(14), 22);
    expect(wdHitPx(20), greaterThan(22));
  });

  test('a tap opens the nearest device under the finger, and nothing when none is near', () {
    final c = cam(19);
    final a = dev('AA:00:00:00:00:01', 35.6, -82.5), b = dev('AA:00:00:00:00:02', 35.6002, -82.5);
    final pa = c.latLngToScreenOffset(const LatLng(35.6, -82.5));
    expect(wdDeviceAt(c, pa + const Offset(6, 4), [a, b]), same(a));
    final pb = c.latLngToScreenOffset(const LatLng(35.6002, -82.5));
    expect(wdDeviceAt(c, pb + const Offset(-5, 8), [a, b]), same(b));
    expect(wdDeviceAt(c, pa + const Offset(120, 0), [a, b]), isNull);
  });

  test('zoomed in close the finger can land further off the dot and still get it', () {
    final d = dev('AA:00:00:00:00:03', 35.6, -82.5);
    final off = const Offset(24, 0);
    final z14 = cam(14), z21 = cam(21);
    expect(wdDeviceAt(z14, z14.latLngToScreenOffset(const LatLng(35.6, -82.5)) + off, [d]), isNull);
    expect(wdDeviceAt(z21, z21.latLngToScreenOffset(const LatLng(35.6, -82.5)) + off, [d]), same(d));
  });
}
