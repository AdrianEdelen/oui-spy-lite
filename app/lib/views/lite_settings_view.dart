import 'dart:async';

import 'package:flutter/foundation.dart' show defaultTargetPlatform, TargetPlatform;
import 'package:flutter/material.dart';

import '../data/alert_catalog_gen.dart';
import '../data/ble_link.dart';
import '../data/blue_modes.dart';
import '../data/exp_flags.dart';
import '../data/firmware.dart';
import '../data/lite_updater.dart';
import '../data/repo_firmware.dart';
import '../data/settings.dart';
import '../data/signatures.dart' show litePresets;
import '../data/updater.dart' show appVersion;
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'console_view.dart';
import 'doctor_view.dart';
import 'follow_view.dart' show FollowSettings, setFollowMine, setKnownDevice;
import 'lite_firmware_view.dart';
import 'lite_signatures_view.dart';
import 'pairing_pin.dart';
import 'saved_maps_view.dart';

/// Tab 2: Single consolidated Settings screen split cleanly into
/// Connection, OUI-SPY Board (live hardware only), This Phone (local only), and Appearance.
class LiteSettingsView extends StatefulWidget {
  const LiteSettingsView({super.key});

  @override
  State<LiteSettingsView> createState() => _LiteSettingsViewState();
}

class _LiteSettingsViewState extends State<LiteSettingsView> {
  double? _boardVolDraft;
  double? _phoneVolDraft;
  String _bundledBuild = '';
  String _cachedTag = '';
  bool _boardAdvancedOpen = false;
  bool _phoneCatsOpen = false;
  String _presetBusy = '';
  bool _audioBusy = false;
  bool _volBusy = false;
  bool _bleScanBusy = false;
  String _catBusy = '';
  InstalledAppInfo? _appInfo;
  AppUpdateCheckResult? _appUpdate;
  bool _appChecking = false;
  bool _appInstalling = false;
  int _appDlGot = 0;
  int _appDlTotal = 0;
  String _appUpdateMsg = '';
  String _appUpdateErr = '';

  Settings get s => App.I.s;

  Widget _spinner() => const SizedBox(
    width: 14,
    height: 14,
    child: CircularProgressIndicator(strokeWidth: 2),
  );

  @override
  void initState() {
    super.initState();
    fwBundled().then((b) {
      if (!mounted) return;
      setState(() => _bundledBuild = '${b['ouispyblue']?['build'] ?? ''}');
    });
    RepoFwService.I.loadCached().then((c) {
      if (!mounted || c == null) return;
      setState(() => _cachedTag = RepoFwService.formatCachedTag(c.meta));
    });
    if (ExpFlags.inAppUpdater) {
      LiteAppUpdater.I.readInstalledInfo().then((info) {
        if (!mounted) return;
        setState(() => _appInfo = info);
      });
    }
  }

  Future<void> _checkAppUpdate() async {
    if (!ExpFlags.inAppUpdater || _appChecking || _appInstalling) return;
    setState(() {
      _appChecking = true;
      _appUpdateErr = '';
      _appUpdateMsg = 'Checking GitHub for ${currentAppChannel.label} updates...';
    });
    try {
      final res = await LiteAppUpdater.I.checkForUpdate();
      if (!mounted) return;
      setState(() {
        _appInfo = res.installed;
        _appUpdate = res;
        _appUpdateMsg = res.message;
      });
    } catch (e) {
      if (!mounted) return;
      setState(() {
        _appUpdateMsg = '';
        _appUpdateErr = '$e';
      });
    } finally {
      if (mounted) setState(() => _appChecking = false);
    }
  }

  Future<void> _installAppUpdate() async {
    if (!ExpFlags.inAppUpdater || _appInstalling || _appChecking) return;
    final candidate = _appUpdate?.candidate;
    if (candidate == null || !(_appUpdate?.updateAvailable ?? false)) return;
    setState(() {
      _appInstalling = true;
      _appDlGot = 0;
      _appDlTotal = candidate.apk.size;
      _appUpdateErr = '';
      _appUpdateMsg = 'Preparing ${candidate.manifest.version}...';
    });
    try {
      final res = await LiteAppUpdater.I.downloadAndInstall(
        candidate,
        onProgress: (got, total) {
          if (!mounted) return;
          setState(() {
            _appDlGot = got;
            _appDlTotal = total;
            _appUpdateMsg = 'Downloading ${candidate.manifest.version}...';
          });
        },
      );
      if (!mounted) return;
      setState(() {
        if (res.status == AppInstallStatus.refused) {
          _appUpdateErr = res.message;
          _appUpdateMsg = '';
        } else {
          _appUpdateMsg = res.message;
          if (_appUpdate != null && res.status == AppInstallStatus.needsPermission) {
            _appUpdate = AppUpdateCheckResult(
              installed: _appUpdate!.installed,
              candidate: candidate,
              updateAvailable: true,
              alreadyDownloaded: true,
              message: res.message,
            );
          }
        }
      });
    } catch (e) {
      if (!mounted) return;
      setState(() {
        _appUpdateMsg = '';
        _appUpdateErr = '$e';
      });
    } finally {
      if (mounted) setState(() => _appInstalling = false);
    }
  }

  Future<void> _setAudio({bool? buzzer, bool? led}) async {
    final b = Board.I;
    if (_audioBusy || !b.attached || b.buzzerOn == null || b.ledOn == null) return;
    final nextBuz = buzzer ?? b.buzzerOn!;
    final nextLed = led ?? b.ledOn!;
    setState(() => _audioBusy = true);
    try {
      final res = await b.setAudio(buzzer: nextBuz, led: nextLed);
      if (!res.ok) {
        App.I.m.toast('Board did not confirm: ${res.error}');
        return;
      }
      if (buzzer == true && s.quickSilence) {
        s.quickSilence = false;
        s.preSilenceBoardBuzzer = null;
        s.pendingBoardSilence = null;
        App.I.m.setMuteAll(false);
        await s.save();
      }
      App.I.m.toast(
        buzzer != null
            ? (nextBuz ? 'Board buzzer on (confirmed)' : 'Board buzzer off (confirmed)')
            : (nextLed ? 'Alert LED on (confirmed)' : 'Alert LED off (confirmed)'),
      );
    } finally {
      if (mounted) setState(() => _audioBusy = false);
    }
  }

  Future<void> _pickBle() async {
    if (!await blePermission()) {
      App.I.m.toast('Allow Bluetooth (Nearby devices) to scan for your board');
      return;
    }
    final st = await bleStatus(wait: const Duration(seconds: 3));
    if (st != BleStatus.ready) {
      App.I.m.toast(switch (st) {
        BleStatus.poweredOff => 'Turn Bluetooth on first',
        BleStatus.locationServicesDisabled => 'Turn Location on to scan for Bluetooth boards',
        BleStatus.unauthorized => 'Allow Bluetooth permission in Android Settings',
        _ => 'Bluetooth is not available',
      });
      return;
    }
    if (!mounted) return;
    final near = scanBoards();
    final pick = await showSheet<BleBoard>(
      context: context,
      builder: (c) => SafeArea(
        child: FutureBuilder<List<BleBoard>>(
          future: near,
          builder: (c, snap) => ListView(
            shrinkWrap: true,
            padding: const EdgeInsets.only(bottom: 16),
            children: [
              const Padding(
                padding: EdgeInsets.fromLTRB(16, 4, 16, 8),
                child: Text('Nearby OUI-SPY boards', style: T.label),
              ),
              if (!snap.hasData)
                const Padding(
                  padding: EdgeInsets.all(24),
                  child: Center(child: CircularProgressIndicator()),
                )
              else if (snap.data!.isEmpty)
                const Padding(
                  padding: EdgeInsets.fromLTRB(16, 8, 16, 20),
                  child: Text('No OUI-SPY board advertising nearby. Default pairing PIN is 123456.', style: T.meta),
                )
              else
                for (final b in snap.data!)
                  if (b.hidden && b.id == s.bleId && s.bleName.isNotEmpty ? s.bleName : b.name case final name)
                    ListTile(
                      leading: IconTile(Ph.bluetooth, C.accent),
                      title: Text(name),
                      subtitle: Text(b.hidden && name != hiddenBoardName ? '${b.id} · name hidden' : b.id, style: T.code),
                      trailing: Text('${b.rssi} dBm', style: T.code.copyWith(color: C.rssi(b.rssi))),
                      onTap: () => Navigator.pop(c, BleBoard(b.id, name, b.rssi, hidden: b.hidden)),
                    ),
            ],
          ),
        ),
      ),
    );
    if (pick == null) return;
    s.bleId = pick.id;
    s.bleName = pick.name;
    s.useBle = true;
    await s.save();
    await App.I.pick();
    if (mounted) setState(() {});
  }

  Future<void> _togglePreset(String id, bool currentlyOn) async {
    if (!Board.I.attached || _presetBusy.isNotEmpty) return;
    setState(() => _presetBusy = id);
    try {
      final res = await Board.I.detSetPresetChecked(id, !currentlyOn);
      if (!res.ok) {
        App.I.m.toast(res.err ?? 'Could not update preset');
      } else {
        App.I.m.toast('${!currentlyOn ? 'Enabled' : 'Disabled'} $id');
        await Board.I.send('det');
      }
    } finally {
      if (mounted) setState(() => _presetBusy = '');
    }
  }

  Future<void> _toggleBoardCat(String cat, String label, bool nextOn) async {
    final b = Board.I;
    if (!b.attached || !b.hasLiteFw || _catBusy.isNotEmpty) return;
    setState(() => _catBusy = cat);
    try {
      final res = await b.setBuzzCat(cat, nextOn);
      if (!res.ok) {
        App.I.m.toast('Board did not confirm $label: ${res.error}');
        return;
      }
      App.I.m.toast('Board $label ${nextOn ? 'on' : 'muted'} (confirmed)');
    } finally {
      if (mounted) setState(() => _catBusy = '');
    }
  }

  List<BoardBuzzCat> _displayBoardCats(Board b) {
    final raw = List<BoardBuzzCat>.from(b.effectiveBuzzCats);
    raw.sort((a, z) {
      final oa = alertCategoryById(a.id)?.uiOrder ?? 1000 + a.bit;
      final oz = alertCategoryById(z.id)?.uiOrder ?? 1000 + z.bit;
      final cmp = oa.compareTo(oz);
      return cmp != 0 ? cmp : a.bit.compareTo(z.bit);
    });
    return raw;
  }

  String _toneLabel(Board b, String id) {
    for (final t in b.effectiveBuzzTones) {
      if (t.id == id) return t.label;
    }
    return id;
  }

  void _openBoardTonesSheet() {
    final b = Board.I;
    if (!b.attached || !b.hasLiteFw || b.buzzCats == null || b.buzzCats!.isEmpty) return;
    bool resetting = false;
    showSheet(
      context: context,
      builder: (c) => StatefulBuilder(
        builder: (c, setSheet) => ListenableBuilder(
          listenable: b,
          builder: (c, _) {
            final cats = _displayBoardCats(b);
            final hasCustom = cats.any((x) => x.tone != x.defaultTone);
            return SafeArea(
              child: ListView(
                shrinkWrap: true,
                padding: const EdgeInsets.fromLTRB(16, 4, 16, 20),
                children: [
                  const Text('Board Alert Tones', style: T.label),
                  const SizedBox(height: 4),
                  const Text('Changes apply to the board piezo buzzer only (not phone sounds).', style: T.meta),
                  const SizedBox(height: 8),
                  for (final cat in cats)
                    ListTile(
                      contentPadding: EdgeInsets.zero,
                      leading: Icon(Ph.waveform, size: 20, color: cat.tone != cat.defaultTone ? C.accent : C.muted),
                      title: Text(alertCategoryById(cat.id)?.label ?? cat.label, style: T.row.copyWith(fontSize: 14)),
                      subtitle: Text(
                        '${_toneLabel(b, cat.tone)}${cat.tone == cat.defaultTone ? ' · default' : ''}',
                        style: T.meta,
                      ),
                      trailing: const Icon(Ph.caretRight, size: 16, color: C.muted),
                      onTap: resetting ? null : () => _pickBoardToneSheet(cat),
                    ),
                  if (hasCustom) ...[
                    const Divider(height: 20, color: C.line),
                    Btn(
                      resetting ? 'Resetting...' : 'Reset tones to defaults',
                      icon: Ph.arrowsClockwise,
                      kind: BtnKind.tonal,
                      color: C.soft,
                      onTap: resetting
                          ? null
                          : () async {
                              setSheet(() => resetting = true);
                              try {
                                final res = await b.resetBuzzTones();
                                if (!res.ok) {
                                  App.I.m.toast('Board did not confirm tone reset: ${res.error}');
                                  return;
                                }
                                App.I.m.toast('Board alert tones reset to defaults (confirmed)');
                              } finally {
                                if (c.mounted) setSheet(() => resetting = false);
                              }
                            },
                    ),
                  ],
                ],
              ),
            );
          },
        ),
      ),
    );
  }

  void _pickBoardToneSheet(BoardBuzzCat cat) {
    final b = Board.I;
    if (!b.attached || !b.hasLiteFw) return;
    String busyTone = '';
    showSheet(
      context: context,
      builder: (c) => StatefulBuilder(
        builder: (c, setSheet) => ListenableBuilder(
          listenable: b,
          builder: (c, _) {
            final currentTone = b.buzzCatTone(cat.id);
            final tones = b.effectiveBuzzTones;
            return SafeArea(
              child: ListView(
                shrinkWrap: true,
                padding: const EdgeInsets.fromLTRB(16, 4, 16, 20),
                children: [
                  Text('${alertCategoryById(cat.id)?.label ?? cat.label} tone', style: T.label),
                  const SizedBox(height: 6),
                  for (final t in tones)
                    ListTile(
                      contentPadding: EdgeInsets.zero,
                      leading: Icon(
                        t.id == currentTone ? Ph.checkCircle : Ph.waveform,
                        size: 20,
                        color: t.id == currentTone ? C.green : C.muted,
                      ),
                      title: Text(t.label, style: T.row.copyWith(fontSize: 14)),
                      subtitle: t.id == cat.defaultTone ? const Text('Default', style: T.meta) : null,
                      trailing: Row(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          if (busyTone == t.id) ...[_spinner(), const SizedBox(width: 8)],
                          if (t.id != 'off')
                            TextButton(
                              style: TextButton.styleFrom(
                                padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 4),
                                minimumSize: Size.zero,
                                tapTargetSize: MaterialTapTargetSize.shrinkWrap,
                              ),
                              onPressed: () async {
                                final res = await b.testBoardBeep(t.id);
                                if (!res.ok) App.I.m.toast('Board did not confirm test: ${res.error}');
                              },
                              child: Text('Test', style: TextStyle(fontFamily: sans, fontSize: 12.5, fontWeight: FontWeight.w600, color: C.accent)),
                            ),
                        ],
                      ),
                      onTap: busyTone.isNotEmpty
                          ? null
                          : () async {
                              setSheet(() => busyTone = t.id);
                              try {
                                final res = await b.setBuzzTone(cat.id, t.id);
                                if (!res.ok) {
                                  App.I.m.toast('Board did not confirm tone: ${res.error}');
                                  return;
                                }
                                App.I.m.toast('${alertCategoryById(cat.id)?.label ?? cat.label} tone set to ${t.label} (confirmed)');
                                if (c.mounted) Navigator.pop(c);
                              } finally {
                                if (c.mounted) setSheet(() => busyTone = '');
                              }
                            },
                    ),
                ],
              ),
            );
          },
        ),
      ),
    );
  }

  void _openMutedSheet() {
    showSheet(
      context: context,
      builder: (c) => StatefulBuilder(
        builder: (c, setSheet) => ListenableBuilder(
          listenable: Listenable.merge([App.I.m, s]),
          builder: (c, _) {
            final muted = App.I.m.muted.toList()..sort();
            final known = s.knownDevices.toList()..sort();
            final mine = s.followMine.toList()..sort();
            return SafeArea(
              child: ListView(
                shrinkWrap: true,
                padding: const EdgeInsets.fromLTRB(16, 4, 16, 20),
                children: [
                  const Text('Muted devices', style: T.label),
                  const SizedBox(height: 6),
                  if (muted.isEmpty)
                    const Padding(
                      padding: EdgeInsets.symmetric(vertical: 8),
                      child: Text('No muted devices.', style: T.meta),
                    )
                  else
                    for (final mac in muted)
                      ListTile(
                        contentPadding: EdgeInsets.zero,
                        title: Text(deviceTitle(mac)),
                        subtitle: Text(mac, style: T.code),
                        trailing: TextButton(
                          onPressed: () {
                            App.I.m.toggleMute(mac);
                            s.muted = Set<String>.from(App.I.m.muted);
                            s.save();
                            setSheet(() {});
                          },
                          child: const Text('Unmute'),
                        ),
                      ),
                  const Divider(height: 24, color: C.line),
                  const Text('Known devices (ignored)', style: T.label),
                  const SizedBox(height: 6),
                  if (known.isEmpty)
                    const Padding(
                      padding: EdgeInsets.symmetric(vertical: 8),
                      child: Text('No devices marked as known.', style: T.meta),
                    )
                  else
                    for (final mac in known)
                      ListTile(
                        contentPadding: EdgeInsets.zero,
                        title: Text(deviceTitle(mac)),
                        subtitle: Text(mac, style: T.code),
                        trailing: TextButton(
                          onPressed: () {
                            setKnownDevice(mac, false);
                            setSheet(() {});
                          },
                          child: const Text('Remove'),
                        ),
                      ),
                  const Divider(height: 24, color: C.line),
                  const Text('My devices (ignored by Following)', style: T.label),
                  const SizedBox(height: 6),
                  if (mine.isEmpty)
                    const Padding(
                      padding: EdgeInsets.symmetric(vertical: 8),
                      child: Text('No devices marked as yours.', style: T.meta),
                    )
                  else
                    for (final mac in mine)
                      ListTile(
                        contentPadding: EdgeInsets.zero,
                        title: Text(deviceTitle(mac)),
                        subtitle: Text(mac, style: T.code),
                        trailing: TextButton(
                          onPressed: () {
                            setFollowMine(mac, false);
                            setSheet(() {});
                          },
                          child: const Text('Remove'),
                        ),
                      ),
                ],
              ),
            );
          },
        ),
      ),
    );
  }

  Future<void> _openFirmware() async {
    await Navigator.of(context).push(
      MaterialPageRoute(builder: (_) => const LiteFirmwareView()),
    );
    final c = await RepoFwService.I.loadCached();
    if (mounted) setState(() => _cachedTag = c == null ? '' : RepoFwService.formatCachedTag(c.meta));
  }

  bool _phoneCatVal(String cat) => switch (cat) {
    'flock' => s.sndFlock,
    'police' => s.sndPolice,
    'glasses' => s.sndGlasses,
    'tracker' => s.sndTracker,
    'follow' => s.sndFollow,
    'drone' => s.sndDrone,
    _ => s.sndHit,
  };

  void _setPhoneCat(String cat, bool v) {
    switch (cat) {
      case 'flock':
        s.sndFlock = v;
      case 'police':
        s.sndPolice = v;
      case 'glasses':
        s.sndGlasses = v;
      case 'tracker':
        s.sndTracker = v;
      case 'follow':
        s.sndFollow = v;
      case 'drone':
        s.sndDrone = v;
      default:
        s.sndHit = v;
    }
    unawaited(s.save());
    setState(() {});
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: Listenable.merge([App.I.m, Board.I, s, reconTheme]),
      builder: (context, _) {
        final b = Board.I;
        final connected = b.attached;
        final bleConnected = App.I.ble?.link.open ?? false;
        final usbConnected = App.I.onCable;
        final fwMatches = b.firmware.isNotEmpty && _bundledBuild.isNotEmpty && fwIsCurrent(b.firmware, _bundledBuild);
        final audioKnown = b.buzzerOn != null && b.ledOn != null;
        final hasPresets = b.ctl.det['presets'] is Map;

        const boardCats = <(String, String)>[
          ('flock', 'Flock / ALPR'),
          ('police', 'Police'),
          ('glasses', 'Glasses'),
          ('tracker', 'Tracker'),
          ('follow', 'Following'),
          ('drone', 'Drone'),
          ('hit', 'Other'),
        ];

        final phoneVol = (_phoneVolDraft ?? s.volume.clamp(20, 100).toDouble()).clamp(20.0, 100.0);

        return ListView(
          padding: const EdgeInsets.only(bottom: 32),
          children: [
            // ---- Connection ----
            Group(
              title: 'Connection',
              top: 12,
              children: [
                Tile(
                  icon: Ph.bluetooth,
                  color: bleConnected ? C.green : C.accent,
                  title: 'Bluetooth',
                  subtitle: Text(
                    s.bleName.isNotEmpty ? '${s.bleName}${bleConnected ? ' · connected' : ' · offline'}' : 'Not paired · default PIN 123456',
                    style: T.meta,
                  ),
                  trailing: Switch(
                    value: s.useBle,
                    onChanged: (v) async {
                      if (v && s.bleId.isEmpty) {
                        await _pickBle();
                        return;
                      }
                      s.useBle = v;
                      await s.save();
                      await App.I.pick();
                      if (mounted) setState(() {});
                    },
                  ),
                ),
                Tile(
                  icon: Ph.magnifyingGlass,
                  color: C.soft,
                  title: 'Pick OUI-SPY Board',
                  subtitle: const Text('Scan nearby Bluetooth boards', style: T.meta),
                  onTap: _pickBle,
                ),
                Tile(
                  icon: Ph.usb,
                  color: usbConnected ? C.green : C.muted,
                  title: 'USB Cable',
                  subtitle: Text(usbConnected ? 'Connected' : 'Plug in with a data cable', style: T.meta),
                  trailing: Switch(
                    value: s.useUsb,
                    onChanged: (v) async {
                      s.useUsb = v;
                      await s.save();
                      await App.I.pick();
                      if (mounted) setState(() {});
                    },
                  ),
                ),
              ],
            ),

            // ---- OUI-SPY Board (live hardware only) ----
            Group(
              title: 'OUI-SPY Board',
              children: [
                if (!connected)
                  const Padding(
                    padding: EdgeInsets.fromLTRB(16, 12, 16, 12),
                    child: Row(
                      children: [
                        Icon(Ph.plugs, size: 17, color: C.muted),
                        SizedBox(width: 10),
                        Expanded(
                          child: Text(
                            'Board offline — connect over Bluetooth or USB to edit board settings.',
                            style: T.meta,
                          ),
                        ),
                      ],
                    ),
                  )
                else ...[
                  Tile(
                    icon: Ph.speakerHigh,
                    color: b.buzzerOn == true ? C.accent : C.muted,
                    title: 'Board Buzzer',
                    subtitle: Text(
                      b.buzzerOn == null ? 'Syncing from board...' : 'Hardware piezo on the OUI-SPY',
                      style: T.meta,
                    ),
                    trailing: Row(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        if (_audioBusy) ...[_spinner(), const SizedBox(width: 8)],
                        Switch(
                          value: b.buzzerOn ?? false,
                          onChanged: audioKnown && !_audioBusy ? (v) => unawaited(_setAudio(buzzer: v)) : null,
                        ),
                      ],
                    ),
                  ),
                  Tile(
                    icon: Ph.lightbulb,
                    color: b.ledOn == true ? C.amber : C.muted,
                    title: 'Alert LED',
                    subtitle: Text(
                      b.ledOn == null ? 'Syncing from board...' : 'On-board status LED for detections',
                      style: T.meta,
                    ),
                    trailing: Row(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        if (_audioBusy) ...[_spinner(), const SizedBox(width: 8)],
                        Switch(
                          value: b.ledOn ?? false,
                          onChanged: audioKnown && !_audioBusy ? (v) => unawaited(_setAudio(led: v)) : null,
                        ),
                      ],
                    ),
                  ),
                  if (!b.hasLiteFw)
                    Tile(
                      icon: Ph.slidersHorizontal,
                      color: C.amber,
                      title: 'Board Buzzer Volume',
                      subtitle: const Text('Install OUI-SPY Lite firmware for more features', style: T.meta),
                      trailing: const Tag('Install', color: C.amber),
                      onTap: _openFirmware,
                    )
                  else if (b.buzzVol == null)
                    Tile(
                      icon: Ph.slidersHorizontal,
                      color: C.muted,
                      title: 'Board Buzzer Volume',
                      subtitle: const Text('Syncing from board...', style: T.meta),
                      trailing: Text('--', style: T.code.copyWith(color: C.muted)),
                    )
                  else
                    Padding(
                      padding: const EdgeInsets.fromLTRB(16, 10, 16, 10),
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.stretch,
                        children: [
                          Row(
                            children: [
                              const Expanded(child: Text('Board Buzzer Volume', style: T.row)),
                              if (_volBusy) ...[_spinner(), const SizedBox(width: 8)],
                              Text('${(_boardVolDraft ?? b.buzzVol!.toDouble()).round()}%', style: T.code.copyWith(color: C.text)),
                            ],
                          ),
                          Slider(
                            value: (_boardVolDraft ?? b.buzzVol!.toDouble()).clamp(0.0, 100.0),
                            min: 0,
                            max: 100,
                            divisions: 20,
                            onChanged: _volBusy ? null : (v) => setState(() => _boardVolDraft = v),
                            onChangeEnd: _volBusy
                                ? null
                                : (v) async {
                                    final target = v.round();
                                    setState(() {
                                      _boardVolDraft = v;
                                      _volBusy = true;
                                    });
                                    try {
                                      final res = await b.setBuzzVol(target, pip: true);
                                      App.I.m.toast(
                                        res.ok
                                            ? 'Board volume set to ${b.buzzVol ?? target}% (confirmed)'
                                            : 'Board did not confirm volume: ${res.error}',
                                      );
                                    } finally {
                                      if (mounted) {
                                        setState(() {
                                          _volBusy = false;
                                          _boardVolDraft = null;
                                        });
                                      }
                                    }
                                  },
                          ),
                        ],
                      ),
                    ),
                  if (b.hasLiteFw) ...[
                    const Divider(indent: 16, endIndent: 16, color: C.line),
                    Padding(
                      padding: const EdgeInsets.fromLTRB(16, 10, 16, 12),
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Row(
                            children: [
                              const Expanded(child: Text('Board Buzzer Categories', style: T.row)),
                              if (_catBusy.isNotEmpty) _spinner(),
                            ],
                          ),
                          const SizedBox(height: 8),
                          if (b.buzzCatMask == null)
                            const Text('Syncing board alert categories...', style: T.meta)
                          else if (ExpFlags.customAlertTones)
                            Wrap(
                              spacing: 6,
                              runSpacing: 6,
                              children: [
                                for (final cat in _displayBoardCats(b))
                                  () {
                                    final on = b.buzzCatState(cat.bit) == true;
                                    final label = alertCategoryById(cat.id)?.label ?? cat.label;
                                    return Chip2(
                                      label,
                                      on: on,
                                      off: _catBusy.isNotEmpty,
                                      onTap: () => unawaited(_toggleBoardCat(cat.id, label, !on)),
                                    );
                                  }(),
                              ],
                            )
                          else
                            Wrap(
                              spacing: 6,
                              runSpacing: 6,
                              children: [
                                for (final (cat, label) in boardCats)
                                  () {
                                    final bit = Board.catBits[cat] ?? 0;
                                    final on = b.buzzCatState(bit) == true;
                                    return Chip2(
                                      label,
                                      on: on,
                                      off: _catBusy.isNotEmpty,
                                      onTap: () => unawaited(_toggleBoardCat(cat, label, !on)),
                                    );
                                  }(),
                              ],
                            ),
                        ],
                      ),
                    ),
                    if (ExpFlags.customAlertTones && b.buzzCats != null && b.buzzCats!.isNotEmpty) ...[
                      const Divider(indent: 16, endIndent: 16, color: C.line),
                      Tile(
                        icon: Ph.waveform,
                        color: C.accent,
                        title: 'Board Alert Tones',
                        subtitle: const Text('Customize the board piezo melody for each alert category', style: T.meta),
                        trailing: Text(
                          '${b.buzzCats!.where((c) => c.tone != c.defaultTone).length} custom',
                          style: T.meta,
                        ),
                        onTap: _openBoardTonesSheet,
                      ),
                    ],
                  ],
                  const Divider(indent: 16, endIndent: 16, color: C.line),
                  Padding(
                    padding: const EdgeInsets.fromLTRB(16, 10, 16, 12),
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Row(
                          children: [
                            const Expanded(child: Text('What to Detect', style: T.row)),
                            if (_presetBusy.isNotEmpty) _spinner(),
                          ],
                        ),
                        const SizedBox(height: 8),
                        if (!hasPresets)
                          const Text('Syncing detection presets...', style: T.meta)
                        else
                          Wrap(
                            spacing: 6,
                            runSpacing: 6,
                            children: [
                              for (final (id, label) in litePresets)
                                Chip2(
                                  label,
                                  on: b.ctl.presetOn(id),
                                  off: _presetBusy.isNotEmpty,
                                  onTap: () => unawaited(_togglePreset(id, b.ctl.presetOn(id))),
                                ),
                            ],
                          ),
                      ],
                    ),
                  ),
                  Tile(
                    icon: Ph.listChecks,
                    color: C.muted,
                    title: 'Custom Signatures',
                    subtitle: const Text('Add or remove individual rules on the board', style: T.meta),
                    off: b.nodeId.isEmpty,
                    onTap: b.nodeId.isEmpty
                        ? null
                        : () => Navigator.of(context).push(
                              MaterialPageRoute(builder: (_) => LiteSignaturesView(nodeId: b.nodeId)),
                            ),
                  ),
                ],
                Tile(
                  icon: Ph.cpu,
                  color: !connected ? C.muted : (b.hasLiteFw ? C.green : C.amber),
                  title: 'OUI-SPY Lite Firmware',
                  subtitle: Text(
                    !connected
                        ? (_cachedTag.isNotEmpty
                              ? 'Cached from GitHub: $_cachedTag'
                              : 'Bundled: ${_bundledBuild.isEmpty ? 'ouispyblue-lite.bin' : _bundledBuild}')
                        : b.hasLiteFw
                        ? 'Installed${fwMatches ? ' · up to date' : (_cachedTag.isNotEmpty ? ' · $_cachedTag cached' : '')}'
                        : 'Stock firmware · install OUI-SPY Lite firmware for more features',
                    style: T.meta,
                  ),
                  trailing: Tag('Update', color: C.accent),
                  onTap: _openFirmware,
                ),
                Tile(
                  icon: Ph.firstAid,
                  color: C.accent,
                  title: 'OUI-SPY Doctor',
                  subtitle: const Text('Health checks, RF intake, buzzer & LED tests', style: T.meta),
                  onTap: () => Navigator.of(context).push(
                    MaterialPageRoute(builder: (_) => const DoctorView()),
                  ),
                ),
                if (connected)
                  ExpansionTile(
                    initiallyExpanded: _boardAdvancedOpen,
                    onExpansionChanged: (v) => setState(() => _boardAdvancedOpen = v),
                    title: const Text('Board Advanced', style: T.row),
                    iconColor: C.muted,
                    collapsedIconColor: C.muted,
                    shape: const Border(),
                    collapsedShape: const Border(),
                    children: [
                      const Divider(color: C.line),
                      Padding(
                        padding: const EdgeInsets.fromLTRB(16, 12, 16, 12),
                        child: Row(
                          children: [
                            Expanded(
                              child: Column(
                                crossAxisAlignment: CrossAxisAlignment.start,
                                children: [
                                  const Text('BLE Scan Duty', style: T.row),
                                  if (b.bleScanPct == null) const Text('Syncing...', style: T.meta),
                                ],
                              ),
                            ),
                            if (_bleScanBusy) ...[_spinner(), const SizedBox(width: 6)],
                            for (final pct in [30, 50, 70]) ...[
                              const SizedBox(width: 6),
                              Chip2(
                                '$pct%',
                                on: b.bleScanPct == pct,
                                off: _bleScanBusy,
                                onTap: () async {
                                  setState(() => _bleScanBusy = true);
                                  try {
                                    final res = await b.setBleScanPct(pct);
                                    App.I.m.toast(
                                      res.ok
                                          ? 'Scan duty set to ${b.bleScanPct ?? pct}% (confirmed)'
                                          : 'Board did not confirm scan duty: ${res.error}',
                                    );
                                  } finally {
                                    if (mounted) setState(() => _bleScanBusy = false);
                                  }
                                },
                              ),
                            ],
                          ],
                        ),
                      ),
                      const Divider(indent: 16, endIndent: 16, color: C.line),
                      Tile(
                        icon: Ph.password,
                        color: C.muted,
                        title: 'Bluetooth PIN',
                        onTap: () => Navigator.of(context).push(
                          MaterialPageRoute(
                            builder: (_) => const ReconPage(
                              title: 'Bluetooth PIN',
                              body: PairingPinSettings(),
                            ),
                          ),
                        ),
                      ),
                      const Divider(indent: 16, endIndent: 16, color: C.line),
                      Tile(
                        icon: Ph.terminalWindow,
                        color: C.muted,
                        title: 'Raw Console',
                        onTap: () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => const ConsoleView())),
                      ),
                    ],
                  ),
              ],
            ),

            // ---- This Phone (local only; never sends board commands) ----
            Group(
              title: 'This Phone',
              children: [
                Tile(
                  icon: Ph.speakerHigh,
                  color: s.alertSound ? C.accent : C.muted,
                  title: 'Phone Alert Sound',
                  subtitle: const Text('Play alert tones on this phone', style: T.meta),
                  trailing: Switch(
                    value: s.alertSound,
                    onChanged: (v) {
                      s.alertSound = v;
                      unawaited(s.save());
                      setState(() {});
                    },
                  ),
                ),
                Tile(
                  icon: Ph.bell,
                  color: s.notify ? C.accent : C.muted,
                  title: 'Notifications',
                  subtitle: const Text('Show alert banners while app is in background', style: T.meta),
                  trailing: Switch(
                    value: s.notify,
                    onChanged: (v) {
                      s.notify = v;
                      unawaited(s.save());
                      setState(() {});
                    },
                  ),
                ),
                Padding(
                  padding: const EdgeInsets.fromLTRB(16, 10, 16, 6),
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.stretch,
                    children: [
                      Row(
                        children: [
                          const Expanded(child: Text('Phone Alert Volume', style: T.row)),
                          Text('${phoneVol.round()}%', style: T.code.copyWith(color: C.text)),
                        ],
                      ),
                      Slider(
                        value: phoneVol,
                        min: 20,
                        max: 100,
                        divisions: 4,
                        onChanged: (v) => setState(() => _phoneVolDraft = v),
                        onChangeEnd: (v) {
                          s.volume = v.round();
                          unawaited(s.save());
                          setState(() => _phoneVolDraft = null);
                        },
                      ),
                    ],
                  ),
                ),
                Tile(
                  icon: Ph.vibrate,
                  color: C.soft,
                  title: 'Vibrate',
                  trailing: Switch(
                    value: s.vibrate,
                    onChanged: (v) {
                      s.vibrate = v;
                      unawaited(s.save());
                      setState(() {});
                    },
                  ),
                ),
                if (defaultTargetPlatform == TargetPlatform.android)
                  Tile(
                    icon: Ph.bellRinging,
                    color: C.soft,
                    title: 'Sound in silent mode',
                    subtitle: const Text('Play phone alerts on the alarm channel', style: T.meta),
                    trailing: Switch(
                      value: s.alarmSound,
                      onChanged: (v) {
                        s.alarmSound = v;
                        unawaited(s.save());
                        setState(() {});
                      },
                    ),
                  ),
                ExpansionTile(
                  initiallyExpanded: _phoneCatsOpen,
                  onExpansionChanged: (v) => setState(() => _phoneCatsOpen = v),
                  title: const Text('Per-Category Phone Sounds', style: T.row),
                  subtitle: const Text('Controls phone sounds only (does not change board buzzer)', style: T.meta),
                  iconColor: C.muted,
                  collapsedIconColor: C.muted,
                  shape: const Border(),
                  collapsedShape: const Border(),
                  children: [
                    Padding(
                      padding: const EdgeInsets.fromLTRB(16, 4, 16, 12),
                      child: Wrap(
                        spacing: 6,
                        runSpacing: 6,
                        children: [
                          for (final (cat, label) in boardCats)
                            Chip2(
                              label,
                              on: _phoneCatVal(cat),
                              onTap: () => _setPhoneCat(cat, !_phoneCatVal(cat)),
                            ),
                        ],
                      ),
                    ),
                  ],
                ),
                Tile(
                  icon: Ph.bellSlash,
                  color: C.muted,
                  title: 'Muted, Known & My Devices',
                  subtitle: Text('${App.I.m.muted.length} muted · ${s.knownDevices.length} known · ${s.followMine.length} yours', style: T.meta),
                  onTap: _openMutedSheet,
                ),
                Tile(
                  icon: Ph.path,
                  color: C.muted,
                  title: 'Following Sensitivity',
                  subtitle: const Text('Distance and duration thresholds', style: T.meta),
                  onTap: () => Navigator.of(context).push(
                    MaterialPageRoute(
                      builder: (_) => const ReconPage(
                        title: 'Following Sensitivity',
                        body: FollowSettings(),
                      ),
                    ),
                  ),
                ),
                Tile(
                  icon: Ph.mapTrifold,
                  color: C.muted,
                  title: 'Offline Maps',
                  subtitle: const Text('Manage cached map regions on this device', style: T.meta),
                  onTap: () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => const SavedMapsView())),
                ),
              ],
            ),

            // ---- Appearance ----
            Group(
              title: 'Appearance',
              children: [
                Padding(
                  padding: const EdgeInsets.all(14),
                  child: Wrap(
                    spacing: 8,
                    runSpacing: 8,
                    children: [
                      for (final (i, t) in reconThemes.indexed)
                        Chip2(
                          t.name[0] + t.name.substring(1).toLowerCase(),
                          color: t.accent,
                          on: reconTheme.value == i,
                          onTap: () {
                            pickReconTheme(i);
                            s.theme = t.name;
                            unawaited(s.save());
                          },
                        ),
                    ],
                  ),
                ),
              ],
            ),
            if (ExpFlags.inAppUpdater)
              Builder(
                builder: (_) {
                  final ch = currentAppChannel;
                  final tagColor = switch (ch) {
                    AppChannel.experimental => C.amber,
                    AppChannel.rc => C.cyan,
                    AppChannel.stable => C.green,
                  };
                  final info = _appInfo;
                  final verText = info?.displayVersion ?? appVersion;
                  final buildNum = info?.versionCode;
                  final update = _appUpdate;
                  final canInstall = (update?.updateAvailable ?? false) && update?.candidate != null;
                  final alreadyDl = update?.alreadyDownloaded ?? false;
                  final pct = _appDlTotal > 0 ? (_appDlGot / _appDlTotal).clamp(0.0, 1.0) : null;
                  String mb(int b) => '${(b / (1024 * 1024)).toStringAsFixed(1)} MB';

                  return Group(
                    title: 'App & Updates',
                    children: [
                      Tile(
                        icon: Ph.downloadSimple,
                        color: tagColor,
                        title: 'OUI-SPY Lite',
                        subtitle: Text(
                          buildNum != null ? 'Version $verText · Build $buildNum' : 'Version $verText',
                          style: T.meta,
                        ),
                        trailing: Tag(ch.label, color: tagColor),
                      ),
                      const Divider(indent: 16, endIndent: 16, color: C.line),
                      Padding(
                        padding: const EdgeInsets.fromLTRB(16, 12, 16, 14),
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            if (_appUpdateMsg.isNotEmpty) ...[
                              Text(_appUpdateMsg, style: T.meta.copyWith(color: C.soft)),
                              const SizedBox(height: 8),
                            ],
                            if (_appUpdateErr.isNotEmpty) ...[
                              Text(_appUpdateErr, style: T.meta.copyWith(color: C.red)),
                              const SizedBox(height: 8),
                            ],
                            if (_appInstalling) ...[
                              LinearProgressIndicator(value: pct, minHeight: 5),
                              const SizedBox(height: 6),
                              Text(
                                _appDlTotal > 0 ? '${mb(_appDlGot)} / ${mb(_appDlTotal)}' : mb(_appDlGot),
                                style: T.code.copyWith(color: C.muted),
                              ),
                              const SizedBox(height: 10),
                            ],
                            Wrap(
                              spacing: 8,
                              runSpacing: 8,
                              children: [
                                if (canInstall)
                                  FilledButton.icon(
                                    onPressed: (_appChecking || _appInstalling) ? null : _installAppUpdate,
                                    icon: _appInstalling ? _spinner() : Icon(Ph.downloadSimple, size: 16),
                                    label: Text(alreadyDl ? 'Install Update' : 'Download & Install'),
                                  ),
                                OutlinedButton.icon(
                                  onPressed: (_appChecking || _appInstalling) ? null : _checkAppUpdate,
                                  icon: _appChecking ? _spinner() : Icon(Ph.arrowsClockwise, size: 16),
                                  label: Text(canInstall ? 'Check Again' : 'Check for Updates'),
                                ),
                              ],
                            ),
                          ],
                        ),
                      ),
                    ],
                  );
                },
              )
            else if (isExperimentalBuild)
              Padding(
                padding: const EdgeInsets.fromLTRB(20, 12, 20, 0),
                child: Text(
                  'Channel: Experimental${appBuildSha.isNotEmpty ? ' · $appBuildSha' : ''}',
                  style: T.meta,
                ),
              )
            else if (isRcBuild)
              Padding(
                padding: const EdgeInsets.fromLTRB(20, 12, 20, 0),
                child: Text(
                  'Channel: RC · $appVersion',
                  style: T.meta,
                ),
              ),
          ],
        );
      },
    );
  }
}
