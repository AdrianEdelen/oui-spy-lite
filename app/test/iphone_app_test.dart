// The iPhone app (sideloaded with AltStore or SideStore, no App Store): what it does that the
// Android app does not, each run as an iPhone (debugDefaultTargetPlatformOverride):
//   - no board on USB (iOS lets no app open a USB serial port): Board on USB off whatever was
//     kept, Bluetooth on from a first launch in its place, and the app's words name Bluetooth
//     alone where a phone's name Bluetooth or USB;
//   - updates: it looks for the release's .ipa, and Install opens the release's page (it cannot
//     install itself); a release with no .ipa named in its signed manifest is refused;
//   - files: what is saved goes to the app's documents (the Files app shows them under On My
//     iPhone, OUI-SPY Recon), firmware is read from a folder there, and what the app keeps for
//     itself (Talk, FPV, probes, exports before they are saved) goes to its support folder, which
//     the Files app does not show;
//   - sounds: an alert's tone is the one a phone and a desktop play, written where iOS takes a
//     notification's sound from (the app's Library/Sounds).
// And the same run as an Android phone, unchanged.
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/firmware.dart' show fwFolders, fwPathHint;
import 'package:ouispy_mesh/data/public_files.dart';
import 'package:ouispy_mesh/data/release_manifest.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/sounds.dart';
import 'package:ouispy_mesh/data/tones.dart';
import 'package:ouispy_mesh/data/update_source.dart';
import 'package:ouispy_mesh/data/updater.dart';
import 'package:ouispy_mesh/data/usb_link.dart' show boardLinks, usbHere;
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

class _Paths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  _Paths(this.d);
  final Directory d;
  @override
  Future<String?> getApplicationSupportPath() async => '${d.path}/support';
  @override
  Future<String?> getApplicationDocumentsPath() async => '${d.path}/documents';
  @override
  Future<String?> getTemporaryPath() async => '${d.path}/tmp';
  @override
  Future<String?> getDownloadsPath() async => '${d.path}/Downloads';
  @override
  Future<String?> getLibraryPath() async => '${d.path}/library';
}

const _sum = 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad';

FoundRelease _release(List<String> names) => FoundRelease(
  ReleaseManifest(app: appId, version: '0.2.999', build: 99999, channel: publicRepo, files: [for (final n in names) ReleaseFile(n, 3, _sum)]),
  {},
);

/// A source that answers with [found] (none: [noFile] says whether a release lacked the file
/// asked for), and remembers what was asked for. Nothing is ever downloaded from it.
class _Source extends UpdateSource {
  _Source(this.found, {this.lacking = false}) : super(publicRepo);
  final FoundRelease? found;
  final bool lacking;
  final asked = <String>[];
  int downloads = 0;
  @override
  Future<FoundRelease?> newest({required String app, required String suffix, bool prereleases = false, Map<String, String> keys = releaseKeys}) async {
    asked.add(suffix);
    noFile = found == null && lacking;
    return found;
  }

  @override
  Future<File> download(FoundRelease rel, ReleaseFile f, File into, {void Function(int got, int size)? progress, bool goOn = false}) async {
    downloads++;
    throw StateError('an iPhone downloads nothing itself');
  }
}

void main() {
  late Directory tmp;

  setUp(() async {
    tmp = await Directory.systemTemp.createTemp('iphone-test');
    PathProviderPlatform.instance = _Paths(tmp);
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
  });
  tearDown(() async {
    debugDefaultTargetPlatformOverride = null;
    await tmp.delete(recursive: true);
  });

  void iphone() => debugDefaultTargetPlatformOverride = TargetPlatform.iOS;

  group('no board on USB', () {
    test('an iPhone has none, and its words name Bluetooth alone', () {
      iphone();
      expect(usbHere, isFalse);
      expect(boardLinks, 'Bluetooth');
      debugDefaultTargetPlatformOverride = TargetPlatform.android;
      expect(usbHere, isTrue);
      expect(boardLinks, 'Bluetooth or USB');
    });

    test("an iPhone's first launch: Bluetooth on, USB off", () async {
      iphone();
      final s = Settings();
      expect((s.useBle, s.useUsb), (true, false));
      await s.load();
      expect((s.useBle, s.useUsb, s.useDash, s.bleId), (true, false, true, ''), reason: 'no board until one is picked: the app never takes one by itself');
    });

    test('an iPhone keeps USB off whatever was kept, and Bluetooth as it was switched', () async {
      iphone();
      SharedPreferences.setMockInitialValues({'useUsb': true, 'source': 'usb', 'useBle': false});
      final s = Settings();
      await s.load();
      expect((s.useBle, s.useUsb), (false, false));
    });

    test("an Android phone's first launch is as it was: USB on, Bluetooth off", () async {
      debugDefaultTargetPlatformOverride = TargetPlatform.android;
      final s = Settings();
      await s.load();
      expect((s.useBle, s.useUsb, s.useDash), (false, true, true));
    });
  });

  group('updates', () {
    late Updater u;
    late List<Uri> opened;
    late List<String> said;
    setUp(() {
      u = Updater.I;
      u.build = 300;
      opened = [];
      said = [];
      u.openPage = (url) async {
        opened.add(url);
        return true;
      };
    });

    test("an iPhone looks for the release's .ipa and says where it is", () async {
      iphone();
      expect(Updater.iphone, isTrue);
      expect(Updater.desktop, isFalse);
      final s = _Source(_release(['oui-spy-recon-0.2.999.apk', 'oui-spy-recon-0.2.999.ipa']));
      u.source = s;
      final f = await u.check();
      expect(s.asked, ['.ipa']);
      expect(f, isNotNull);
      expect(u.state, 'version 0.2.999 is out (signed, on GitHub): its release page has the .ipa for AltStore or SideStore');
    });

    test('no release with the iPhone app in it, said so', () async {
      iphone();
      u.source = _Source(null, lacking: true);
      expect(await u.check(), isNull);
      expect(u.state, 'no release carries the iPhone app yet');
    });

    test("Install opens the release's page, and downloads nothing", () async {
      iphone();
      final s = _Source(null);
      u.source = s;
      await u.install(_release(['oui-spy-recon-0.2.999.ipa']), say: said.add);
      expect(opened, [Uri.parse('https://github.com/$publicRepo/releases/tag/mobile-v0.2.999+99999')]);
      expect(said, ['its release page is open: download the .ipa there and open it in AltStore or SideStore']);
      expect(s.downloads, 0);
    });

    test('a release whose signed manifest names no .ipa is refused, no page opened', () async {
      iphone();
      await u.install(_release(['oui-spy-recon-0.2.999.apk']), say: said.add);
      expect(said, ['refused: the release names no iPhone app']);
      expect(opened, isEmpty);
    });

    test('no browser to open the page: said, with the page', () async {
      iphone();
      u.openPage = (url) async => false;
      await u.install(_release(['oui-spy-recon-0.2.999.ipa']), say: said.add);
      expect(said, ['could not open https://github.com/$publicRepo/releases/tag/mobile-v0.2.999+99999']);
    });

    test('an older or the same build is refused before anything', () async {
      iphone();
      u.build = 99999;
      await u.install(_release(['oui-spy-recon-0.2.999.ipa']), say: said.add);
      expect(said.single, startsWith('refused: build 99999 is not newer'));
      expect(opened, isEmpty);
    });
  });

  group('files', () {
    test("an iPhone saves into its documents, which the Files app shows, and says so", () async {
      iphone();
      final src = File('${tmp.path}/W.wigle.csv')..writeAsStringSync('a,b\r\n');
      final to = await PublicFiles.save(src.path, name: 'W.wigle.csv', sub: 'Wardrives');
      expect(to, '${tmp.path}/documents/Wardrives/W.wigle.csv');
      expect(File(to!).readAsStringSync(), 'a,b\r\n');
      expect(PublicFiles.placeOf('Wardrives'), 'Files (On My iPhone, OUI-SPY Recon, Wardrives)');
      expect(PublicFiles.placeName, 'Files');
    });

    test("an iPhone keeps its own files out of the Files app's sight", () async {
      iphone();
      expect((await appOwnDir()).path, '${tmp.path}/support');
      debugDefaultTargetPlatformOverride = TargetPlatform.android;
      expect((await appOwnDir()).path, '${tmp.path}/documents');
    });

    test("an iPhone reads firmware from its firmware folder in the Files app, made for it", () async {
      iphone();
      final d = await fwFolders();
      expect(d.map((x) => x.path), ['${tmp.path}/documents/firmware']);
      expect(d.single.existsSync(), isTrue);
      expect(await fwPathHint(), '${tmp.path}/documents/firmware/firmware.bin');
    });
  });

  group('sounds', () {
    test("an iPhone's alert tone is the phone's own, written once into Library/Sounds and named", () async {
      iphone();
      final snd = Sounds.I..s = Settings();
      final v = snapVolume(snd.s.volume);
      for (final e in [Sfx.hit, Sfx.lost]) {
        final name = await snd.iosTone(e);
        expect(name, '${toneName(e, v)}.wav');
        expect(File('${tmp.path}/library/Sounds/$name').readAsBytesSync(), toneWav(tunes[e]!, v));
      }
      // asked again: the file there is used as it is
      final f = File('${tmp.path}/library/Sounds/${toneName(Sfx.hit, v)}.wav')..writeAsBytesSync([1, 2, 3]);
      expect(await snd.iosTone(Sfx.hit), '${toneName(Sfx.hit, v)}.wav');
      expect(f.readAsBytesSync(), [1, 2, 3]);
      expect(Directory('${tmp.path}/library/Sounds').listSync().where((x) => x.path.endsWith('.tmp')), isEmpty);
    });
  });
}
