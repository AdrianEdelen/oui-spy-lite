// Shared by the FPV screen's tests: a connection that records what the app sends, the
// receiver's status packets, a scan pass with a drone close by, the documents folder in a
// temporary one, the app's fonts and a picture of the screen.
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/fpv.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';

/// A connection that records what the app sends it.
class FpvSink implements Backend {
  final sent = <String>[];
  @override
  final console = Console();
  @override
  String get label => 'usb';
  @override
  Future<bool> sendLine(String line) async {
    sent.add(line);
    return true;
  }

  @override
  dynamic noSuchMethod(Invocation i) => super.noSuchMethod(i);
}

/// A status packet as the receiver sends it (INFO, link_proto.h): scanning by default, and
/// nothing on the channel (the receiver's own noise, no sync).
List<int> fpvInfoPayload(int ch, {int gain = 56, int power = 1, int error = 1, bool scanning = true, int rows = 0, bool survey = false, bool hop = false}) {
  final p = List<int>.filled(20, 0);
  p[0] = 2;
  p[1] = rows;
  p[2] = (rows > 0 ? 0x02 : 0) | (scanning ? 0x10 : 0) | (survey ? 0x40 : 0) | (hop ? 0x80 : 0);
  p[3] = fpvMhz[ch] & 0xFF;
  p[4] = fpvMhz[ch] >> 8;
  p[5] = gain;
  p[6] = error;
  p[12] = ch;
  p[14] = power;
  return p;
}

/// The channel named [name] (R1..L8).
int fpvCh(String name) => fpvChannelIndex(name);

/// One scan pass, R1 to L8, with a drone close by on A1 (5865 MHz, its picture in sync) and its
/// carrier heard on the channels around it, B8 (5866) as a neighbour's carrier; a second one
/// further off on R2 (5695). Everything else empty. Each channel: (gain, power, error).
final Map<int, (int, int, int)> fpvDronePass = {
  fpvCh('A1'): (34, 84, 0),
  fpvCh('B8'): (36, 70, 7),
  fpvCh('F7'): (44, 40, 1),
  fpvCh('R7'): (50, 18, 1),
  fpvCh('F8'): (50, 16, 1),
  fpvCh('B7'): (53, 11, 1),
  fpvCh('E5'): (54, 10, 1),
  fpvCh('A2'): (54, 9, 1),
  fpvCh('R6'): (56, 8, 1),
  fpvCh('F6'): (57, 7, 1),
  fpvCh('R2'): (46, 30, 0),
  fpvCh('E2'): (52, 12, 1),
  fpvCh('E1'): (53, 10, 1),
};

/// The receiver's status packets of one scan pass ([fpvDronePass], or [pass]), 50 ms apart on
/// the clock [tick] moves, as they come over USB.
void fpvFeedPass(Fpv f, void Function(double s) tick, {Map<int, (int, int, int)>? pass}) {
  for (var ch = 0; ch < 48; ch++) {
    final (gain, power, error) = (pass ?? fpvDronePass)[ch] ?? (56, 1, 1);
    f.feedBytes(linkPacket(linkInfo, 0, 0, fpvInfoPayload(ch, gain: gain, power: power, error: error)));
    tick(0.05);
  }
}

/// The app's documents folder, in a temporary one.
class FpvPaths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  FpvPaths(this.d);
  final Directory d;
  @override
  Future<String?> getApplicationDocumentsPath() async => d.path;
  @override
  Future<String?> getApplicationSupportPath() async => d.path;
  @override
  Future<String?> getTemporaryPath() async => d.path;
}

/// The app's own fonts, so a picture of the screen is the screen.
Future<void> loadAppFonts() async {
  final manifest = jsonDecode(await rootBundle.loadString('FontManifest.json')) as List;
  for (final f in manifest.cast<Map<String, dynamic>>()) {
    final loader = FontLoader(f['family'] as String);
    for (final a in (f['fonts'] as List).cast<Map<String, dynamic>>()) {
      loader.addFont(rootBundle.load(a['asset'] as String));
    }
    await loader.load();
  }
}

/// FPV_PNG_DIR: where the pictures of the screen go (none when it is not set).
final fpvPngDir = Platform.environment['FPV_PNG_DIR'];

/// The widget under [key] as a PNG named [name] in [fpvPngDir].
Future<void> fpvShot(WidgetTester t, GlobalKey key, String name, {required double ratio}) async {
  final dir = fpvPngDir;
  if (dir == null) return;
  await t.runAsync(() async {
    final b = key.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: ratio);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

/// The view at [w] x [h] logical pixels, [dpr] to one.
void fpvSize(WidgetTester t, double w, double h, double dpr) {
  t.view.physicalSize = Size(w * dpr, h * dpr);
  t.view.devicePixelRatio = dpr;
  addTearDown(t.view.reset);
}
