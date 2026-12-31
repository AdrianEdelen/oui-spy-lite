// The Mac app's frame: one compact header band (the title at its left, the bell and the gear
// at its right, the moon between them), the rings drawn the header's whole width, the tabs
// down a side rail on a wide window, and keys for the tabs (⌘1 to ⌘5) and the search bar
// (⌘F). A phone keeps its own header (the title over the band, the rings from header.png)
// and its bottom bar.
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/talk_chat.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/devices_view.dart';
import 'package:ouispy_mesh/views/search_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

const _names = ['Devices', 'Map', 'Drones', 'FPV', 'Talk', 'Fleet'];

Widget _shell() => MaterialApp(
  theme: buildTheme(),
  home: Shell(pages: [for (final n in _names) Center(child: Text('$n page'))]),
);

void _app() {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s));
}

void _size(WidgetTester t, double w, double h) {
  t.view.physicalSize = Size(w * 2, h * 2);
  t.view.devicePixelRatio = 2;
  addTearDown(t.view.reset);
}

Finder _icon(IconData i) => find.byWidgetPredicate((w) => w is Icon && w.icon == i);

/// A tab's picture: assets/art/[name].
bool _isArt(Widget w, String name) => w is Image && w.image is AssetImage && (w.image as AssetImage).assetName == 'assets/art/$name';

void main() {
  testWidgets('a desktop: one header band with the title in it, the rail, the search right under', (t) async {
    _app();
    _size(t, 1440, 900);
    await t.pumpWidget(_shell());
    await t.pump();

    final title = t.getRect(find.byType(TitleArt));
    expect(title.right, greaterThan(1440 - 40), reason: 'the title at the band\'s right');
    // the bell and the gear at the rail's foot, none in the header
    final bell = t.getRect(_icon(Ph.bell));
    final gear = t.getRect(_icon(Ph.gearSix));
    expect(_icon(Ph.bell), findsOneWidget);
    expect(_icon(Ph.gearSix), findsOneWidget);
    expect(bell.right, lessThan(92), reason: 'the bell on the rail');
    expect(gear.right, lessThan(92), reason: 'the gear on the rail');
    expect(bell.top, greaterThan(t.getRect(find.text('FLEET')).bottom), reason: 'under the tabs');
    expect(gear.top, greaterThan(bell.bottom));
    expect(gear.bottom, greaterThan(900 - 80), reason: 'at the rail\'s foot');
    expect(find.text('SETTINGS'), findsOneWidget);
    expect(find.text('ALERTS'), findsOneWidget);
    // TALK, a tab of its own (the handheld radio), between FPV and Fleet
    final talk = t.getRect(find.text('TALK'));
    expect(talk.right, lessThan(92), reason: 'Talk on the rail');
    expect(talk.top, greaterThan(t.getRect(find.text('FPV')).bottom), reason: 'after FPV');
    expect(talk.bottom, lessThan(t.getRect(find.text('FLEET')).top), reason: 'before Fleet');
    bool isRadio(Widget w) => w is Image && w.image is AssetImage && (w.image as AssetImage).assetName.endsWith('handheld-radio.png');
    expect(find.byWidgetPredicate(isRadio), findsOneWidget, reason: 'its icon the handheld radio, drawn as the others');
    // the lit tab's edge is flat: no glow anywhere on the rail
    final glows = find.byWidgetPredicate((w) => w is AnimatedContainer && w.decoration is BoxDecoration && (w.decoration as BoxDecoration).boxShadow != null);
    expect(glows, findsNothing, reason: 'no glow, ever');
    // every rail icon the same size, on the same centre line; the Drones tab's Mavic and the
    // Devices tab's OUI SPY eye, wide and low pictures, drawn at their tabs' sizes (40, 36) so
    // they read as large as the icons
    final railed = find.byWidgetPredicate((w) => w is Icon || w is Image).evaluate().where((e) => t.getRect(find.byWidget(e.widget)).right < 92).toList();
    final icons = [for (final e in railed) (t.getRect(find.byWidget(e.widget)), _isArt(e.widget, 'marker-mavic.png') ? 40.0 : (_isArt(e.widget, 'eye.png') ? 36.0 : 24.0))];
    expect(icons.length, greaterThanOrEqualTo(14), reason: 'the tabs, the Devices tab\'s own, the bell and the gear');
    expect(icons.where((i) => i.$2 == 40).length, 1, reason: 'Drones: the Mavic on the rail');
    expect(icons.where((i) => i.$2 == 36).length, 1, reason: 'Devices: the OUI SPY eye on the rail');
    for (final (r, size) in icons) {
      expect((r.width, r.height), (size, size), reason: size == 24 ? 'one icon size' : 'a wide picture at its tab\'s size');
      expect(r.center.dx, closeTo(icons.first.$1.center.dx, 0.5), reason: 'one centre line');
    }
    final eye = t.getRect(find.byWidgetPredicate((w) => _isArt(w, 'eye.png')));
    expect(eye.center.dy, lessThan(t.getRect(find.text('DEVICES')).top), reason: 'the eye over DEVICES, the first tab');
    expect(t.getRect(find.byType(TextField)).top, lessThan(100), reason: 'the search bar right under a compact header');
    expect(find.byType(DeskRings), findsOneWidget, reason: 'the rings drawn the header\'s whole width');
    expect(find.byType(HeaderArt), findsNothing);
    expect(t.getRect(find.text('DEVICES')).left, lessThan(92), reason: 'the tabs down the side rail');
    // chat messages heard while the chat is not on view: their count on Talk's icon
    addTearDown(TalkChat.I.resetForTest);
    expect(find.text('2'), findsNothing);
    TalkChat.I.line('CHAT {"from":"AD5484","to":"*","mid":1,"text":"one","mine":0,"old":0,"rssi":-60}', 0);
    TalkChat.I.line('CHAT {"from":"AD5484","to":"*","mid":2,"text":"two","mine":0,"old":0,"rssi":-60}', 0);
    await t.pump();
    final badge = t.getRect(find.text('2'));
    expect(badge.right, lessThan(92), reason: 'on the rail');
    expect(badge.bottom, lessThan(talk.top), reason: "on Talk's icon, over its name");
    expect(badge.top, greaterThan(t.getRect(find.text('FPV')).bottom), reason: "Talk's, not FPV's");
    TalkChat.I.resetForTest(); // (its save a moment later let go)
  }, variant: TargetPlatformVariant.only(TargetPlatform.macOS));

  testWidgets('a desktop: ⌘2 opens the second tab, ⌘F puts the cursor in the search bar', (t) async {
    _app();
    _size(t, 1440, 900);
    await t.pumpWidget(_shell());
    await t.pump();
    expect(find.text('Devices page').hitTestable(), findsOneWidget);

    await t.sendKeyDownEvent(LogicalKeyboardKey.metaLeft);
    await t.sendKeyEvent(LogicalKeyboardKey.digit2);
    await t.sendKeyUpEvent(LogicalKeyboardKey.metaLeft);
    await t.pump();
    expect(find.text('Map page').hitTestable(), findsOneWidget);
    expect(find.text('Devices page').hitTestable(), findsNothing);

    expect(searchFocus.hasFocus, isFalse);
    await t.sendKeyDownEvent(LogicalKeyboardKey.metaLeft);
    await t.sendKeyEvent(LogicalKeyboardKey.keyF);
    await t.sendKeyUpEvent(LogicalKeyboardKey.metaLeft);
    await t.pump();
    expect(searchFocus.hasFocus, isTrue);
  }, variant: TargetPlatformVariant.only(TargetPlatform.macOS));

  testWidgets('a desktop: the Devices tab\'s own tabs down the rail under DEVICES; one picked opens it there', (t) async {
    _app();
    _size(t, 1440, 900);
    await t.pumpWidget(_shell());
    await t.pump();
    devicesTab.value = 0;
    // they run down the rail, under DEVICES and above MAP
    final devices = t.getRect(find.text('DEVICES'));
    final map = t.getRect(find.text('MAP'));
    for (final l in ['FEED', 'DETECT', 'WARDRIVE', 'HUNT', 'SDR', 'SENSORS', 'PCAP']) {
      final r = t.getRect(find.text(l));
      expect(r.left, lessThan(92), reason: '$l on the rail');
      expect(r.top, greaterThan(devices.bottom), reason: '$l under DEVICES');
      expect(r.bottom, lessThan(map.top), reason: '$l above MAP');
    }
    // from another tab, HUNT opens the Devices tab on its Hunt
    await t.sendKeyDownEvent(LogicalKeyboardKey.metaLeft);
    await t.sendKeyEvent(LogicalKeyboardKey.digit2);
    await t.sendKeyUpEvent(LogicalKeyboardKey.metaLeft);
    await t.pump();
    expect(find.text('Map page').hitTestable(), findsOneWidget);
    await t.tap(find.text('HUNT'));
    await t.pump();
    expect(devicesTab.value, 3);
    expect(find.text('Devices page').hitTestable(), findsOneWidget);
    devicesTab.value = 0;
  }, variant: TargetPlatformVariant.only(TargetPlatform.macOS));

  testWidgets('a phone keeps its header: the title over the band, header.png, the bottom bar', (t) async {
    _app();
    _size(t, 412, 915);
    await t.pumpWidget(_shell());
    await t.pump();

    final title = t.getRect(find.byType(TitleArt));
    final bell = t.getRect(_icon(Ph.bell));
    expect(title.bottom, lessThanOrEqualTo(bell.top + 1), reason: 'the title over the band');
    expect(find.byType(HeaderArt), findsOneWidget);
    expect(find.byType(DeskRings), findsNothing);
    expect(t.getRect(find.text('DEVICES')).top, greaterThan(915 - 80), reason: 'the tabs along the bottom');
    expect(find.text('WARDRIVE'), findsNothing, reason: 'no rail: the Devices tab keeps its own bar');
    // bottom left, the Devices tab: the OUI SPY eye over its name, as wide as the bar lets it
    final eye = t.getRect(find.byWidgetPredicate((w) => _isArt(w, 'eye.png')));
    final devices = t.getRect(find.text('DEVICES'));
    expect(eye.left, lessThan(412 / 6), reason: 'the bar\'s first cell, bottom left');
    expect(eye.center.dx, closeTo(devices.center.dx, 1));
    expect(eye.bottom, lessThanOrEqualTo(devices.top));
    expect((eye.width, eye.height), (36.0, 23.0), reason: 'its tab\'s size, the bar\'s icon height');
    // a chat message heard while the chat is not on view: its count on Talk's icon in the bar
    addTearDown(TalkChat.I.resetForTest);
    TalkChat.I.line('CHAT {"from":"AD5484","to":"*","mid":3,"text":"one","mine":0,"old":0,"rssi":-60}', 0);
    await t.pump();
    final badge = t.getRect(find.text('1'));
    final talk = t.getRect(find.text('TALK'));
    expect(badge.center.dx, closeTo(talk.center.dx, 30), reason: "on Talk's icon");
    expect(badge.bottom, lessThan(talk.top));
    TalkChat.I.resetForTest(); // (its save a moment later let go)

    // no desktop keys on a phone
    await t.sendKeyDownEvent(LogicalKeyboardKey.metaLeft);
    await t.sendKeyEvent(LogicalKeyboardKey.digit2);
    await t.sendKeyUpEvent(LogicalKeyboardKey.metaLeft);
    await t.pump();
    expect(find.text('Devices page').hitTestable(), findsOneWidget);
  });
}
