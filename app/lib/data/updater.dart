// App updates over the air, no store: from GitHub releases only, and only releases signed with a
// release key. Each release carries release.json, a manifest signed with Ed25519 that names the
// release (the app, version, build, tag) and every file in it with its size and sha256
// (release_manifest.dart); the app has the keys' public halves built in. Before anything is
// installed the app checks the signature, that the build is higher than its own, and the
// downloaded file's size and sha256 against the manifest, so whoever can change the releases on
// GitHub still cannot ship an update. Everything is fetched over HTTPS from GitHub's own hosts
// (update_source.dart).
// Where: the public releases repo ([publicRepo]), read with no token. A test build may name a
// private repo instead (--dart-define=UPDATE_REPO=owner/name with --dart-define=GH_TOKEN, a
// read-only token from a file on the build machine, never in git); the token goes to
// api.github.com alone. A build for the public repo never carries or sends one.
// Android: the app downloads the APK itself (over HTTPS, from GitHub's hosts only), checks its
// size and sha256 against the signed manifest (a file that does not match is deleted; one that does
// is kept until it is installed, so it is never downloaded twice), and only
// then hands it to ApkInstaller.kt, which checks it is the app it says and, for an update of this
// app, signed with this app's key, before it opens Android's installer (Android refuses a key not
// the app's own as well). A release whose APK has no sha256 is refused.
// An iPhone's app is sideloaded (AltStore or SideStore sign it with the person's own Apple ID; no
// App Store, no TestFlight), and no app on an iPhone can install another: it looks for the
// release's .ipa like the others, and its Install opens that release's page on GitHub, where the
// .ipa is downloaded and opened in AltStore or SideStore ([Updater.iphone]).
// A desktop takes its own file from the same release ([Updater.deskAsset]: the Mac app's
// oui-spy-recon-<version>-macos.zip, the Linux app's oui-spy-recon-<version>-linux-x64.tar.gz):
// downloaded next to the app, checked against the manifest, unpacked, and swapped in for the app
// once it has quit, which then opens again on the new version ([Updater.install]). On the Mac a
// new version must also pass codesign, and carry this app's Developer ID team when it has one.
import 'dart:async';
import 'dart:ffi' show Abi;
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';
import 'package:path_provider/path_provider.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:url_launcher/url_launcher.dart';

import 'app_front.dart';
import 'release_manifest.dart';
import 'steady.dart';
import 'update_source.dart';

export 'update_source.dart' show FoundRelease, publicRepo;

const appVersion = String.fromEnvironment('APP_VERSION', defaultValue: '2027.1.0');
const appBuild = int.fromEnvironment('APP_BUILD', defaultValue: 20270100);

class Updater extends ChangeNotifier {
  Updater._();
  static final I = Updater._();

  /// Where updates come from: the public releases repo, unless this build names another (a
  /// test channel on a private repo).
  static const repo = String.fromEnvironment('UPDATE_REPO', defaultValue: publicRepo);

  /// A read-only token for a private test repo (--dart-define=GH_TOKEN). Never used with the
  /// public repo, whatever a build carries.
  static const _builtInToken = String.fromEnvironment('GH_TOKEN');
  static String get token => repo == publicRepo ? '' : _builtInToken;

  /// Where releases are looked for and fetched from.
  UpdateSource source = UpdateSource(repo, token: token);

  /// The build this app is (a test sets another).
  @visibleForTesting
  int build = appBuild;

  /// A desktop build (the Mac app, the Linux app): no installer to open; it swaps its own files
  /// for the release's ([deskAsset]).
  static bool get desktop => defaultTargetPlatform != TargetPlatform.android && defaultTargetPlatform != TargetPlatform.iOS;

  /// How this desktop's file in a release ends: the Mac app's zip, the Linux app's tarball for
  /// this computer's processor; '' where there is none (a phone takes the .apk).
  static String get deskAsset => switch (defaultTargetPlatform) {
    TargetPlatform.macOS => '-macos.zip',
    TargetPlatform.linux => Abi.current() == Abi.linuxArm64 ? '-linux-arm64.tar.gz' : '-linux-x64.tar.gz',
    _ => '',
  };

  /// An iPhone: sideloaded, it cannot install itself. It finds the release's .ipa, and Install
  /// opens the release's page ([releasePage]) for AltStore or SideStore to take it from.
  static bool get iphone => defaultTargetPlatform == TargetPlatform.iOS;

  /// What this build installs from: its desktop file, an iPhone's .ipa, else an APK.
  static String get _want => desktop && deskAsset.isNotEmpty ? deskAsset : (iphone ? '.ipa' : '.apk');

  static String get _deskName => defaultTargetPlatform == TargetPlatform.macOS ? 'Mac' : 'Linux';

  /// Before a desktop quits to swap in a new version: what waits is written (main.dart).
  static Future<void> Function()? beforeRestart;
  bool auto = true; // look once a day
  FoundRelease? found;
  String state = ''; // checking, up to date, downloading 42%, refused: ...

  Future<void> load() async {
    final p = await SharedPreferences.getInstance();
    auto = p.getBool('updateAuto') ?? true;
    // the repo and token once typed into Settings: updates come from the signed releases repo
    // built in now, and a token kept for nothing is not kept
    await p.remove('updateRepo');
    await p.remove('updateToken');
    if (!kIsWeb && Platform.isAndroid) unawaited(_clearDownloads());
  }

  /// Where an update's APK is downloaded and checked, and Android's installer takes it from (the
  /// app's own files, updates/: res/xml/filepaths.xml).
  static Future<Directory> _updates() async => Directory('${(await getApplicationSupportDirectory()).path}/updates');

  /// A release's APK there, by its build and its signed sha256: whole and checked, or with .part
  /// what has come of it so far. It stays until it is installed, so leaving the app, Android's
  /// installer or its question about installs never costs the download.
  static String _apkName(int build, String sha256) => '$build-$sha256.apk';

  /// At launch: the APK of a newer version than this one stays, everything else there goes, so
  /// none lingers once it is installed. (ota_update/: where the plugin that did this before kept
  /// its downloads.)
  static Future<void> _clearDownloads() async {
    try {
      final old = Directory('${(await getApplicationSupportDirectory()).path}/ota_update');
      if (await old.exists()) await old.delete(recursive: true);
    } catch (_) {}
    try {
      await clearInstalled(await _updates());
    } catch (_) {}
  }

  @visibleForTesting
  static Future<void> clearInstalled(Directory d, {String? keep, int mine = appBuild}) async {
    if (!await d.exists()) return;
    await for (final e in d.list()) {
      final m = RegExp(r'^(\d{1,9})-[0-9a-f]{64}\.apk(\.part)?$').firstMatch(e.path.split('/').last);
      if (e is File && m != null && int.parse(m.group(1)!) > mine && (keep == null || e.path.split('/').last.startsWith(keep))) continue;
      try {
        await e.delete(recursive: true);
      } catch (_) {}
    }
  }

  Future<void> save() async {
    final p = await SharedPreferences.getInstance();
    await p.setBool('updateAuto', auto);
    notifyListeners();
  }

  /// The look at launch, if on and the last one was over 10 minutes ago.
  Future<void> maybeAuto() async {
    if (!auto) return;
    final p = await SharedPreferences.getInstance();
    final last = p.getInt('updateLast') ?? 0;
    final now = timeNow().millisecondsSinceEpoch;
    if (now - last < const Duration(minutes: 10).inMilliseconds) return;
    await p.setInt('updateLast', now);
    await check();
  }

  /// The newest signed release, kept in [found] when its build is higher than this one's.
  Future<FoundRelease?> check() async {
    state = 'checking';
    notifyListeners();
    FoundRelease? best;
    try {
      best = await source.newest(app: appId, suffix: _want);
      state = best == null
          ? (source.noFile && desktop && deskAsset.isNotEmpty
                ? 'no release carries the $_deskName app yet'
                : source.noFile && iphone
                ? 'no release carries the iPhone app yet'
                : 'no release on $repo yet')
          : best.build > build
          ? await _downloaded(best)
                ? 'version ${best.version} is downloaded: tap to install'
                : (iphone ? 'version ${best.version} is out (signed, on GitHub): its release page has the .ipa for AltStore or SideStore' : 'version ${best.version} is ready (signed, from GitHub)')
          : 'up to date';
    } on ReleaseRefused catch (e) {
      state = 'refused: ${e.why}';
    } on SourceError catch (e) {
      state = e.why;
    } catch (_) {
      state = 'the update check failed';
    }
    found = best != null && best.build > build ? best : null;
    notifyListeners();
    return found;
  }

  /// Whether [r]'s APK is on the phone already (checked again before it is installed).
  static Future<bool> _downloaded(FoundRelease r) async {
    if (kIsWeb || !Platform.isAndroid) return false;
    final f = r.manifest.fileEnding('.apk');
    if (f == null) return false;
    try {
      final at = File('${(await _updates()).path}/${_apkName(r.build, f.sha256)}');
      return await at.exists() && await at.length() == f.size;
    } catch (_) {
      return false;
    }
  }

  /// An install is under way: one at a time.
  bool _installing = false;
  bool get busy => _installing;

  /// What the install last said; null before one (update_banner.dart).
  String? said;

  /// The build whose banner was put away, until the app is opened again.
  int? later;
  void putOff() {
    later = found?.build;
    notifyListeners();
  }

  /// Installs a release found by [check]: Android downloads and checks it and opens the installer
  /// ([androidInstall]), a desktop swaps itself for it. Only a signed release of this app, a build
  /// higher than this one: nothing else (the TAK plugin, the one other thing it installed, went
  /// on 2026-11-25).
  Future<void> install(FoundRelease r, {void Function(String)? say}) async {
    final sayIt = say ??
        (String s) {
          state = said = s;
          notifyListeners();
        };
    if (r.manifest.app != appId) return sayIt('refused: ${r.manifest.app} is not this app');
    if (r.build <= build) return sayIt('refused: build ${r.build} is not newer than this one ($build)');
    if (_installing) return sayIt('an install is already under way');
    if (iphone) return _iphoneGet(r, sayIt);
    if (!Platform.isAndroid) {
      if (desktop && deskAsset.isNotEmpty && (Platform.isMacOS || Platform.isLinux)) {
        _installing = true;
        try {
          return await _deskInstall(r, sayIt);
        } finally {
          _installing = false;
          notifyListeners();
        }
      }
      sayIt('this computer updates by building the app again (app/README.md)');
      return;
    }
    _installing = true;
    try {
      await androidInstall(r, sayIt);
    } finally {
      _installing = false;
      notifyListeners();
    }
  }

  /// The installer (ApkInstaller.kt): [path] an APK checked against the signed manifest, which
  /// must be this app, signed with this app's key. Null once Android's installer is open;
  /// 'permission' while this app may not install apps (Android's setting for it was opened);
  /// else why it was refused. A test puts its own in.
  @visibleForTesting
  Future<String?> Function(String path) apkInstaller = _apkInstall;

  static const _apk = MethodChannel('ouispy/apk');
  static Future<String?> _apkInstall(String path) => _apk.invokeMethod<String>('install', {'path': path});

  /// The page of release [r] on GitHub, in the repo updates come from.
  static Uri releasePage(FoundRelease r) => Uri.https('github.com', '/$repo/releases/tag/${r.manifest.tag}');

  /// Opens a page in the browser (Safari on an iPhone). A test puts its own in.
  @visibleForTesting
  Future<bool> Function(Uri url) openPage = (u) => launchUrl(u, mode: LaunchMode.externalApplication);

  /// An iPhone's update: the release must carry the iPhone app (its .ipa named in the signed
  /// manifest); its page opens, where the .ipa is downloaded and opened in AltStore or SideStore,
  /// which install it over this one, its data kept.
  Future<void> _iphoneGet(FoundRelease r, void Function(String) sayIt) async {
    if (r.manifest.fileEnding('.ipa') == null) return sayIt('refused: the release names no iPhone app');
    final page = releasePage(r);
    bool opened;
    try {
      opened = await openPage(page);
    } catch (_) {
      opened = false;
    }
    sayIt(opened ? 'its release page is open: download the .ipa there and open it in AltStore or SideStore' : 'could not open $page');
  }

  /// Once the app is in front (at once when it is): Android opens no installer for an app that is
  /// not, and may hold its download still.
  static Future<void> _front() async {
    final front = AppFront.I;
    if (front.value) return;
    final back = Completer<void>();
    void look() {
      if (front.value && !back.isCompleted) back.complete();
    }

    front.addListener(look);
    try {
      await back.future;
    } finally {
      front.removeListener(look);
    }
  }

  /// How long a download that broke off waits before it goes on (a test's: not at all).
  @visibleForTesting
  Duration again = const Duration(seconds: 2);

  /// Android's update of the app, every check before the next and none
  /// skipped: the release's APK must have a sha256 in the signed manifest; the app downloads it
  /// itself from GitHub over HTTPS ([UpdateSource.download]: its size and that sha256 checked, a
  /// file that does not match deleted); then [apkInstaller] checks its package and its key and
  /// opens Android's installer. A refused APK is deleted. One that is whole stays till it is
  /// installed and is not downloaded again, its sha256 checked again each time; a download that
  /// broke off goes on where it was, and the installer waits for the app to be in front. [into]:
  /// where it goes (a test's folder; else the app's files, updates/).
  @visibleForTesting
  Future<void> androidInstall(FoundRelease r, void Function(String) sayIt, {Directory? into}) async {
    final f = r.manifest.fileEnding('.apk');
    if (f == null) return sayIt('refused: the release names no APK');
    if (!RegExp(r'^[0-9a-f]{64}$').hasMatch(f.sha256)) return sayIt('refused: the release gives its APK no sha256');
    try {
      final dir = into ?? await _updates();
      await dir.create(recursive: true);
      final name = _apkName(r.build, f.sha256);
      await clearInstalled(dir, keep: name);
      final apk = File('${dir.path}/$name');
      if (await apk.exists() && !(await apk.length() == f.size && await sha256OfFile(apk) == f.sha256)) await apk.delete();
      if (!await apk.exists()) await (await _androidGet(r, f, File('${apk.path}.part'), sayIt)).rename(apk.path);
      if (!AppFront.I.value) {
        sayIt('downloaded: the installer opens when you are back here');
        await _front();
      }
      sayIt('checking the APK');
      final why = await apkInstaller(apk.path);
      if (why == null) return sayIt('downloaded: tap to open the installer again');
      if (why == 'permission') return sayIt('allow installs from this app (Android asks once), then tap to install: it is downloaded');
      await apk.delete();
      sayIt('refused: $why');
    } on ReleaseRefused catch (e) {
      sayIt('refused: ${e.why}');
    } on SourceError catch (e) {
      sayIt(e.why);
    } catch (_) {
      sayIt('update failed');
    }
  }

  /// [f] downloaded into [part]. Broken off with some of it there, it goes on by itself: once the
  /// app is in front again, three times in a row without a byte at most.
  Future<File> _androidGet(FoundRelease r, ReleaseFile f, File part, void Function(String) sayIt) async {
    var shown = -1;
    var had = 0;
    for (var dry = 0; ;) {
      if (shown < 0) sayIt('downloading 0%');
      shown = shown < 0 ? 0 : shown;
      try {
        return await source.download(
          r,
          f,
          part,
          goOn: true,
          progress: (got, size) {
            final pc = size > 0 ? got * 100 ~/ size : 0;
            if (pc != shown) {
              shown = pc;
              sayIt('downloading $pc%');
            }
          },
        );
      } on SourceError {
        final has = await part.exists() ? await part.length() : 0;
        dry = has > had ? 0 : dry + 1;
        had = has;
        if (has == 0) rethrow;
        if (dry >= 3) throw SourceError('the download stopped at $shown%: tap to go on');
        await _front();
        await Future<void>.delayed(again);
      }
    }
  }

  // ---- a desktop's update

  /// Where this desktop app is: the Mac's .app bundle, the Linux bundle's folder (the
  /// executable with its lib/ and data/). Null where that can't be told.
  static String? deskAppDir() {
    final exe = Platform.resolvedExecutable;
    if (Platform.isMacOS) {
      final i = exe.indexOf('.app/Contents/MacOS/');
      return i < 0 ? null : exe.substring(0, i + 4);
    }
    if (Platform.isLinux) return File(exe).parent.path;
    return null;
  }

  bool _deskBusy = false;

  /// A desktop's update: the release's file for this computer downloaded next to the app (the
  /// same disk, so the swap is a rename), checked against the signed manifest (size and sha256),
  /// unpacked there; on the Mac the new app's code signature must check out too, and carry this
  /// app's Developer ID team when it has one. Then the app writes what waits and quits, and a
  /// small script swaps the new version in for the old one (the old put back if that fails) and
  /// opens it.
  Future<void> _deskInstall(FoundRelease r, void Function(String) sayIt) async {
    if (_deskBusy) return;
    if (r.manifest.app != appId || r.build <= build) return sayIt('refused: not a newer build of this app');
    final app = deskAppDir();
    if (app == null) return sayIt('could not tell where the app is: update it by hand');
    if (Platform.isLinux && !await linuxBundleAlone(app, Platform.resolvedExecutable.split('/').last)) {
      return sayIt("the app's folder ($app) holds more than the app: unpack the new version into a folder of its own, or update by hand");
    }
    final f = r.manifest.fileEnding(deskAsset);
    if (f == null) return sayIt('no release carries the $_deskName app yet');
    _deskBusy = true;
    Directory? tmp;
    var handedOn = false;
    try {
      try {
        tmp = await Directory(app).parent.createTemp('.oui-spy-update-');
      } catch (_) {
        return sayIt("can't write next to the app (${Directory(app).parent.path}): move it to a folder of yours, or update it by hand");
      }
      sayIt('downloading 0%');
      var shown = 0;
      final file = await source.download(
        r,
        f,
        File('${tmp.path}/${f.name}'),
        progress: (got, size) {
          final pc = size > 0 ? got * 100 ~/ size : 0;
          if (pc != shown) {
            shown = pc;
            sayIt('downloading $pc%');
          }
        },
      );
      sayIt('unpacking');
      final into = Directory('${tmp.path}/new');
      await into.create();
      final un = Platform.isMacOS
          ? await Process.run('/usr/bin/ditto', ['-x', '-k', file.path, into.path])
          : await Process.run(File('/usr/bin/tar').existsSync() ? '/usr/bin/tar' : '/bin/tar', ['-xzf', file.path, '-C', into.path]);
      if (un.exitCode != 0) return sayIt('could not unpack the update');
      final fresh = await _deskFind(into);
      if (fresh == null) return sayIt('refused: the update has no app in it');
      if (Platform.isMacOS) {
        final why = await macSignatureProblem(fresh, team: await macTeamOf(app));
        if (why != null) return sayIt('refused: $why');
      }
      final script = File('${tmp.path}/swap.sh');
      await script.writeAsString(deskSwapScript(pid: pid, app: app, fresh: fresh, tmp: tmp.path, mac: Platform.isMacOS, exe: Platform.resolvedExecutable.split('/').last));
      sayIt('restarting on ${r.version}');
      try {
        await beforeRestart?.call();
      } catch (_) {}
      await Process.start('/bin/sh', [script.path], mode: ProcessStartMode.detached);
      handedOn = true;
      exit(0);
    } on ReleaseRefused catch (e) {
      sayIt('refused: ${e.why}');
    } on SourceError catch (e) {
      sayIt(e.why);
    } catch (_) {
      sayIt('update failed');
    } finally {
      _deskBusy = false;
      if (!handedOn) {
        try {
          await tmp?.delete(recursive: true);
        } catch (_) {}
      }
    }
  }

  /// The app in an unpacked update: the Mac's .app; Linux's bundle (the folder that holds an
  /// executable named as this one is, at the top or one folder down).
  Future<String?> _deskFind(Directory into) async {
    if (Platform.isMacOS) {
      await for (final e in into.list()) {
        if (e is Directory && e.path.endsWith('.app')) return e.path;
      }
      return null;
    }
    final exe = Platform.resolvedExecutable.split('/').last;
    if (await File('${into.path}/$exe').exists()) return into.path;
    await for (final e in into.list()) {
      if (e is Directory && await File('${e.path}/$exe').exists()) return e.path;
    }
    return null;
  }

  /// The Linux app's folder holds the bundle and nothing else (its executable [exe], lib/ and
  /// data/): the update swaps the whole folder, and must never take anything of the user's with
  /// it (a bundle unpacked loose into Downloads).
  @visibleForTesting
  static Future<bool> linuxBundleAlone(String dir, String exe) async {
    try {
      final names = [for (final e in Directory(dir).listSync()) e.path.split('/').last];
      return names.contains(exe) && names.contains('lib') && names.contains('data') && names.every({exe, 'lib', 'data'}.contains);
    } catch (_) {
      return false;
    }
  }

  /// The Developer ID team the Mac app at [app] is signed by; '' for one signed ad hoc (a build
  /// of this Mac's own).
  static Future<String> macTeamOf(String app) async {
    try {
      final r = await Process.run('/usr/bin/codesign', ['-dv', app]);
      return macTeamIn('${r.stderr}');
    } catch (_) {
      return '';
    }
  }

  /// The team in what `codesign -dv` says ("TeamIdentifier=ABCDE12345"; "not set" ad hoc).
  @visibleForTesting
  static String macTeamIn(String codesignSays) => RegExp(r'^TeamIdentifier=([A-Z0-9]{10})$', multiLine: true).firstMatch(codesignSays)?.group(1) ?? '';

  /// What a new Mac app must satisfy to replace one signed by [team]: Apple's chain, that team.
  @visibleForTesting
  static String macTeamRequirement(String team) => 'anchor apple generic and certificate leaf[subject.OU] = "$team"';

  /// Why the Mac app at [app] may not be swapped in, or null: its code signature must check out
  /// (codesign --verify --deep --strict) and, when [team] is given, be that Developer ID team's.
  static Future<String?> macSignatureProblem(String app, {String team = ''}) async {
    try {
      final r = await Process.run('/usr/bin/codesign', ['--verify', '--deep', '--strict', if (team.isNotEmpty) '-R=${macTeamRequirement(team)}', app]);
      if (r.exitCode == 0) return null;
      return team.isEmpty ? 'its code signature does not check out' : "it is not signed by this app's developer ($team)";
    } catch (_) {
      return 'its code signature could not be checked';
    }
  }
}

/// The script that finishes a desktop's update once the app has quit: it waits for [pid] to go
/// (30 s at most), moves the app at [app] aside, moves [fresh] into its place (the old one back
/// if that fails), removes the old one and [tmp], and opens the app again ([exe], the Linux
/// bundle's executable).
@visibleForTesting
String deskSwapScript({required int pid, required String app, required String fresh, required String tmp, required bool mac, required String exe}) {
  String q(String v) => "'${v.replaceAll("'", "'\\''")}'";
  return [
    '#!/bin/sh',
    '# OUI SPY: swaps the new version in once the app has quit, then opens it',
    'pid=$pid',
    'app=${q(app)}',
    'fresh=${q(fresh)}',
    'old="\$app.old-\$\$"',
    'i=0',
    'while kill -0 "\$pid" 2>/dev/null && [ "\$i" -lt 300 ]; do sleep 0.1; i=\$((i + 1)); done',
    'if mv "\$app" "\$old"; then',
    '  if mv "\$fresh" "\$app"; then rm -rf "\$old"; else mv "\$old" "\$app"; fi',
    'fi',
    'rm -rf ${q(tmp)}',
    mac ? 'open "\$app"' : 'cd "\$app" && nohup ./${q(exe)} >/dev/null 2>&1 &',
    '',
  ].join('\n');
}
