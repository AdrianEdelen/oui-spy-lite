import 'dart:async';

import 'package:flutter/foundation.dart' show defaultTargetPlatform, TargetPlatform;
import 'package:flutter/material.dart';

import '../data/ble_link.dart';
import '../data/blue_modes.dart';
import '../data/firmware.dart';
import '../data/repo_firmware.dart';
import '../data/settings.dart';
import '../data/sounds.dart';
import '../data/tones.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'console_view.dart';
import 'doctor_view.dart';
import 'follow_view.dart' show FollowSettings, setFollowMine, setKnownDevice;
import 'lite_firmware_view.dart';
import 'node_filters_view.dart' show openSignatures;
import 'pairing_pin.dart';
import 'saved_maps_view.dart';

/// Tab 2: Single consolidated Settings screen — zero duplicated menus.
class LiteSettingsView extends StatefulWidget {
  const LiteSettingsView({super.key});

  @override
  State<LiteSettingsView> createState() => _LiteSettingsViewState();
}

class _LiteSettingsViewState extends State<LiteSettingsView> {
  double? _volDraft;
  String _bundledBuild = '';
  String _cachedTag = '';
  bool _advancedOpen = false;
  String _presetBusy = '';
  bool _audioBusy = false;
  bool _volBusy = false;
  bool _bleScanBusy = false;
  String _catBusy = '';
  String _modeBusy = '';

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
      setState(() => _cachedTag = '${c.meta['tag'] ?? ''}');
    });
    if (Board.I.attached && Board.I.unified) {
      unawaited(Board.I.send('det'));
      unawaited(Board.I.send('blescan'));
    }
  }

  Future<void> _setAudio({bool? buzzer, bool? led}) async {
    final b = Board.I;
    if (_audioBusy || !b.attached) return;
    final nextBuz = buzzer ?? b.buzzerOn ?? true;
    final nextLed = led ?? b.ledOn ?? true;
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
    if (!Board.I.attached) {
      App.I.m.toast('Connect your OUI-SPY first');
      return;
    }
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
    if (mounted) setState(() => _cachedTag = '${c?.meta['tag'] ?? ''}');
  }

  bool _catVal(String cat) => switch (cat) {
    'flock' => s.sndFlock,
    'police' => s.sndPolice,
    'glasses' => s.sndGlasses,
    'tracker' => s.sndTracker,
    'follow' => s.sndFollow,
    'drone' => s.sndDrone,
    _ => s.sndHit,
  };

  void _saveCatLocal(String cat, bool v) {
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
    s.save();
  }

  Future<void> _setCatVal(String cat, String label, bool v) async {
    final b = Board.I;
    if (b.attached && b.hasLiteFw) {
      if (_catBusy.isNotEmpty) return;
      setState(() => _catBusy = cat);
      try {
        final res = await b.setBuzzCat(cat, v);
        if (!res.ok) {
          App.I.m.toast('Board did not confirm $label: ${res.error}');
          return;
        }
        _saveCatLocal(cat, v);
        App.I.m.toast('$label ${v ? 'unmuted' : 'muted'} (confirmed)');
      } finally {
        if (mounted) setState(() => _catBusy = '');
      }
      return;
    }
    _saveCatLocal(cat, v);
    setState(() {});
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: Listenable.merge([App.I.m, Board.I, s, reconTheme]),
      builder: (context, _) {
        final b = Board.I;
        final connected = b.attached;
        final buzzerOn = b.buzzerOn ?? true;
        final ledOn = b.ledOn ?? true;
        final bleConnected = App.I.ble?.link.open ?? false;
        final usbConnected = App.I.onCable;
        final vol = (_volDraft ?? (b.buzzVol ?? 45).toDouble()).clamp(0.0, 100.0);
        final fwMatches = b.firmware.isNotEmpty && _bundledBuild.isNotEmpty && b.firmware.contains(_bundledBuild);

        final cats = <(String, String, IconData, Color, Sfx)>[
          ('flock', 'Flock / ALPR camera', Ph.videoCamera, C.red, Sfx.flock),
          ('police', 'Police / body cam', Ph.shieldWarning, C.amber, Sfx.police),
          ('glasses', 'Smart glasses / wearable', Ph.eyeglasses, C.violet, Sfx.glasses),
          ('tracker', 'Item tracker', Ph.tag, C.orange, Sfx.tracker),
          ('follow', 'Following you', Ph.warning, C.red, Sfx.follow),
          ('drone', 'Drone (Remote ID)', Ph.drone, C.sky, Sfx.drone),
          ('hit', 'Other hits', Ph.broadcast, C.accent, Sfx.hit),
        ];

        const presetList = <(String, String)>[
          ('flock', 'Flock / ALPR'),
          ('police', 'Police'),
          ('axon', 'Axon'),
          ('meta', 'Meta glasses'),
          ('wearables', 'Wearables'),
          ('trackers', 'Trackers'),
          ('drones', 'Drones'),
          ('flipper', 'Flipper'),
          ('vehicles', 'Vehicles'),
        ];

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

            // ---- Buzzer & Alert Sounds ----
            Group(
              title: 'Buzzer & Alert Sounds',
              children: [
                Tile(
                  icon: Ph.speakerHigh,
                  color: buzzerOn ? C.accent : C.muted,
                  title: 'Board Buzzer',
                  subtitle: Text(connected ? 'Hardware piezo on the OUI-SPY' : 'Connect board to toggle', style: T.meta),
                  trailing: Row(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      if (_audioBusy) ...[_spinner(), const SizedBox(width: 8)],
                      Switch(
                        value: buzzerOn,
                        onChanged: connected && !_audioBusy ? (v) => unawaited(_setAudio(buzzer: v)) : null,
                      ),
                    ],
                  ),
                ),
                if (!connected)
                  Tile(
                    icon: Ph.slidersHorizontal,
                    color: C.muted,
                    title: 'Board Buzzer Volume',
                    subtitle: const Text('Connect board to adjust', style: T.meta),
                    trailing: Text('--', style: T.code.copyWith(color: C.muted)),
                  )
                else if (!b.hasLiteFw)
                  Tile(
                    icon: Ph.slidersHorizontal,
                    color: C.amber,
                    title: 'Board Buzzer Volume',
                    subtitle: const Text('Install OUI-SPY Lite firmware for more features', style: T.meta),
                    trailing: const Tag('Install', color: C.amber),
                    onTap: _openFirmware,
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
                            Text('${vol.round()}%', style: T.code.copyWith(color: C.text)),
                          ],
                        ),
                        Slider(
                          value: vol,
                          min: 0,
                          max: 100,
                          divisions: 20,
                          onChanged: _volBusy ? null : (v) => setState(() => _volDraft = v),
                          onChangeEnd: _volBusy
                              ? null
                              : (v) async {
                                  final target = v.round();
                                  setState(() {
                                    _volDraft = v;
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
                                        _volDraft = null;
                                      });
                                    }
                                  }
                                },
                        ),
                      ],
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
                          Text('${s.volume}%', style: T.code.copyWith(color: C.text)),
                        ],
                      ),
                      Slider(
                        value: s.volume.clamp(20, 100).toDouble(),
                        min: 20,
                        max: 100,
                        divisions: 4,
                        onChanged: (v) {
                          s.volume = v.round();
                          s.save();
                          setState(() {});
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
                      s.save();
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
                        s.save();
                        setState(() {});
                      },
                    ),
                  ),
                for (final (cat, label, icon, color, sfx) in cats)
                  Padding(
                    padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 8),
                    child: Row(
                      children: [
                        IconTile(icon, _catVal(cat) ? color : C.muted, size: 32),
                        const SizedBox(width: 12),
                        Expanded(
                          child: Text(label, style: T.row.copyWith(fontSize: 14)),
                        ),
                        TextButton(
                          style: TextButton.styleFrom(
                            padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 4),
                            minimumSize: Size.zero,
                            tapTargetSize: MaterialTapTargetSize.shrinkWrap,
                          ),
                          onPressed: () async {
                            if (s.alertSound) unawaited(Sounds.I.test(sfx));
                            if (b.attached && b.hasLiteFw) {
                              final res = await b.testBoardBeep(cat);
                              if (!res.ok) App.I.m.toast('Board did not confirm test: ${res.error}');
                            }
                          },
                          child: Text('Test', style: TextStyle(fontFamily: sans, fontSize: 12.5, fontWeight: FontWeight.w600, color: C.accent)),
                        ),
                        const SizedBox(width: 4),
                        if (_catBusy == cat) ...[_spinner(), const SizedBox(width: 6)],
                        Switch(
                          value: _catVal(cat),
                          onChanged: _catBusy == cat ? null : (v) => unawaited(_setCatVal(cat, label, v)),
                        ),
                      ],
                    ),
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
              ],
            ),

            // ---- What to Detect ----
            Group(
              title: 'What to Detect',
              children: [
                Padding(
                  padding: const EdgeInsets.all(14),
                  child: Wrap(
                    spacing: 8,
                    runSpacing: 8,
                    children: [
                      for (final (id, label) in presetList)
                        Chip2(
                          label,
                          on: b.ctl.presetOn(id),
                          off: !connected || _presetBusy == id,
                          onTap: () => _togglePreset(id, b.ctl.presetOn(id)),
                        ),
                    ],
                  ),
                ),
                Tile(
                  icon: Ph.listChecks,
                  color: C.muted,
                  title: 'All Signatures & Custom Rules',
                  subtitle: const Text('View, add, or remove individual rules on the board', style: T.meta),
                  off: !connected || b.nodeId.isEmpty,
                  onTap: () => openSignatures(context, b.nodeId, tab: 'list'),
                ),
              ],
            ),

            // ---- Board & Firmware ----
            Group(
              title: 'Board & Firmware',
              children: [
                Tile(
                  icon: Ph.cpu,
                  color: b.hasLiteFw ? C.green : C.amber,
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
                  subtitle: const Text('Run health checks, RF intake, buzzer & LED tests', style: T.meta),
                  onTap: () => Navigator.of(context).push(
                    MaterialPageRoute(builder: (_) => const DoctorView()),
                  ),
                ),
                Tile(
                  icon: Ph.lightbulb,
                  color: ledOn ? C.amber : C.muted,
                  title: 'Alert LED',
                  trailing: Row(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      if (_audioBusy) ...[_spinner(), const SizedBox(width: 8)],
                      Switch(
                        value: ledOn,
                        onChanged: connected && !_audioBusy ? (v) => unawaited(_setAudio(led: v)) : null,
                      ),
                    ],
                  ),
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
                            s.save();
                          },
                        ),
                    ],
                  ),
                ),
              ],
            ),

            // ---- Advanced ----
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 12, 16, 0),
              child: Material(
                color: C.panel,
                shape: RoundedRectangleBorder(
                  borderRadius: BorderRadius.circular(4),
                  side: const BorderSide(color: C.line),
                ),
                clipBehavior: Clip.antiAlias,
                child: ExpansionTile(
                  initiallyExpanded: _advancedOpen,
                  onExpansionChanged: (v) => setState(() => _advancedOpen = v),
                  title: const Text('Advanced', style: T.row),
                  iconColor: C.muted,
                  collapsedIconColor: C.muted,
                  shape: const Border(),
                  collapsedShape: const Border(),
                  children: [
                    const Divider(color: C.line),
                    Tile(
                      icon: Ph.githubLogo,
                      color: C.muted,
                      title: 'GitHub Firmware Repo',
                      subtitle: const Text('Change repo or set private-repo token', style: T.meta),
                      onTap: () async {
                        if (await showRepoConfigDialog(context)) {
                          App.I.m.toast('Saved GitHub firmware repo settings');
                        }
                      },
                    ),
                    const Divider(indent: 16, endIndent: 16, color: C.line),
                    Tile(
                      icon: Ph.terminalWindow,
                      color: C.muted,
                      title: 'Raw Console',
                      onTap: () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => const ConsoleView())),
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
                    Padding(
                      padding: const EdgeInsets.fromLTRB(16, 12, 16, 12),
                      child: Row(
                        children: [
                          const Expanded(child: Text('BLE Scan Duty', style: T.row)),
                          if (_bleScanBusy) ...[_spinner(), const SizedBox(width: 6)],
                          for (final pct in [30, 50, 70]) ...[
                            const SizedBox(width: 6),
                            Chip2(
                              '$pct%',
                              on: b.bleScanPct == pct,
                              off: !connected || _bleScanBusy,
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
                      icon: Ph.mapTrifold,
                      color: C.muted,
                      title: 'Offline Maps',
                      onTap: () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => const SavedMapsView())),
                    ),
                    const Divider(indent: 16, endIndent: 16, color: C.line),
                    Padding(
                      padding: const EdgeInsets.all(14),
                      child: Wrap(
                        spacing: 8,
                        runSpacing: 8,
                        crossAxisAlignment: WrapCrossAlignment.center,
                        children: [
                          if (_modeBusy.isNotEmpty) _spinner(),
                          for (final (id, name) in const [
                            ('detector', 'Detector'),
                            ('flock-wifi', 'Flock Wi-Fi'),
                            ('skyspy', 'Sky Spy'),
                            ('pcap', 'PCAP'),
                          ])
                            Chip2(
                              name,
                              on: b.modeId == id,
                              off: !connected || _modeBusy.isNotEmpty,
                              onTap: () async {
                                setState(() => _modeBusy = id);
                                try {
                                  final res = await b.switchModeConfirmed(id);
                                  App.I.m.toast(
                                    res.ok
                                        ? 'Switched to $name (confirmed)'
                                        : 'Board did not confirm mode $name: ${res.error}',
                                  );
                                } finally {
                                  if (mounted) setState(() => _modeBusy = '');
                                }
                              },
                            ),
                        ],
                      ),
                    ),
                  ],
                ),
              ),
            ),
          ],
        );
      },
    );
  }
}
