// SETTINGS: where the dashboard is (found on the LAN or typed in), the access token, the
// connectors in place (ATAK and Home Assistant, then the dashboard's: no page of their own), how
// alerts reach you, the offline map cache, the vendor table and app updates.
import 'dart:async';

import 'package:flutter/material.dart';
import 'package:flutter/foundation.dart' show defaultTargetPlatform;

import 'add_to_car_tile.dart';
import 'auto_setup_tile.dart';

import '../data/ble_link.dart';
import '../data/blue_modes.dart';
import '../data/car_mode.dart';
import '../data/car_screen.dart';
import '../data/dashboard.dart';
import '../data/desk.dart';
import '../data/mac_serial.dart';
import '../data/map_maker.dart';
import '../data/mcp_grants.dart';
import '../data/mcp_settings.dart';
import '../data/model.dart';
import '../data/recon_gps.dart';
import '../data/tiles.dart';
import '../data/rid_lookup.dart';
import '../data/updater.dart';
import '../data/usb_link.dart' show boardLinks, usbHere, usbNotOnIphone;
import 'tri_view.dart';
import 'board_view.dart' show reconWifiSheet;
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'map_layers.dart' show MeBadge, NodeBadge, meIconId, meIcons, nodeIconId, pickMeIcon, pickNodeIcon;
import 'map_maker_view.dart' show MapMakerTile;
import 'saved_maps_view.dart' show SavedMapsTile;
import 'connectors_view.dart';
import 'credits.dart';
import 'follow_view.dart' show FollowSettings;
import 'home_assistant_view.dart';
import 'mcp_settings_view.dart';
import 'pairing_pin.dart';
import 'recon_card_tile.dart';
import 'secrets_note.dart';
import 'sound_view.dart';
import 'theme_picker.dart';
import 'usb_boards.dart';
import 'vendor_table.dart';
import 'shown.dart' show SelectBuilder;

class SettingsView extends StatefulWidget {
  const SettingsView({super.key});
  @override
  State<SettingsView> createState() => _SettingsViewState();
}

class _SettingsViewState extends State<SettingsView> {
  final s = App.I.s;
  late final host = TextEditingController(text: s.host);
  late final port = TextEditingController(text: '${s.port}');
  late final token = TextEditingController(text: s.token);
  bool showToken = false;
  List<Discovered>? found;
  bool scanning = false;
  (int, int)? cache;

  /// Simple drawing as it was just switched: the app is about to open again with it.
  bool? _simple;

  void _drawSimply(bool on) {
    _simple = on;
    unawaited(() async {
      await Updater.beforeRestart?.call();
      await CarScreen.I.drawSimply(on);
    }());
  }

  @override
  void initState() {
    super.initState();
    _usage();
    unawaited(MapMaker.I.load()); // a map that stopped part of the way: its row says so
  }

  @override
  void dispose() {
    host.dispose();
    port.dispose();
    token.dispose();
    super.dispose();
  }

  Future<void> _usage() async {
    final u = await TileCache.I.usage();
    if (mounted) setState(() => cache = u);
  }

  Future<void> _scan() async {
    setState(() => scanning = true);
    final f = await discoverDashboards(wait: const Duration(seconds: 5));
    if (mounted) {
      setState(() {
        found = f;
        scanning = false;
      });
    }
  }

  /// What the page shows of the model: the connections' states and what they say, the pairing
  /// hint, silence and the silenced devices (by name).
  String _modelSig(Model m) => [
    for (final k in const ['dash', 'usb', 'ble'])
      if (m.conns[k] case final c?) '$k:${c.link}:${c.up}:${c.live}:${c.mode}:${c.lastError.isNotEmpty}:${c.target}:${c.device}:${c.title}' else '$k:-',
    m.conn('dash').link,
    m.pairingHint,
    m.muteAll,
    for (final mac in m.muted) '$mac=${m.labelOf(mac)}',
    MacUsb.I?.status ?? '',
    // a computer's boards on USB (the group under Connections), and the one in use by its name
    if (desktopApp) ...[usbBoardsSig(), usbInUseName(), App.I.usb?.c.up ?? false],
  ].join('|');

  /// Board on USB's line on a computer while it is up: what the board is, its name, its MAC.
  String? _usbUpLine(Conn? c) {
    final b = MacUsb.I?.board;
    if (c == null || b == null) return null;
    return [c.title.split(' · ').first, usbInUseName(), if (b.info.mac.isNotEmpty) b.info.mac].join('  ·  ');
  }

  /// The board let go of, by its name.
  String _letGoName() {
    final f = MacUsb.I!;
    return usbPortName(f.seen.where((p) => p.key == f.letGoKey).firstOrNull ?? UsbPortSeen(f.letGoKey, UsbPortState.letGo, kind: f.kinds[f.letGoKey] ?? '', id: f.idOf(f.letGoKey)));
  }

  /// One connection: its switch, and whether it is up right now. [upLine]: what its line says
  /// while it is up, in place of the board and link; [idle]: its tag while it is on but not
  /// connected, in place of Waiting; [offTag]: its tag while it cannot be had here ([enabled]
  /// false: greyed, its switch taking no taps).
  Widget _conn(
    IconData i,
    String t,
    bool on,
    Conn? c,
    String sub,
    ValueChanged<bool> f, {
    VoidCallback? onTap,
    bool enabled = true,
    String offTag = 'Phone app',
    String? upLine,
    (String, Color)? idle,
  }) {
    on = on && enabled;
    final up = on && c != null && c.up;
    final (String st, Color col) = !enabled
        ? (offTag, C.silk)
        : !on
        ? ('Off', C.silk)
        : !up && idle != null
        ? idle
        : (c == null || c.link == Link.off)
        ? (c?.lastError.isNotEmpty == true ? 'Not connected' : 'Waiting', C.amber)
        : switch (c.link) {
            Link.up => (c.live ? 'Live' : (c.mode == 'demo' ? 'Demo' : 'Home down'), c.live ? C.green : C.amber),
            Link.connecting => ('Connecting', C.amber),
            Link.refused => ('Refused', C.red),
            Link.off => ('Off', C.silk),
          };
    return InkWell(
      onTap: enabled ? onTap : null,
      child: Padding(
        padding: const EdgeInsets.fromLTRB(16, 8, 10, 8),
        child: Row(
          children: [
            IconTile(i, up ? C.green : (on ? C.accent : C.muted)),
            const SizedBox(width: 12),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  // the status tag sits after the name, or drops under it when they don't fit
                  Wrap(
                    spacing: 8,
                    runSpacing: 4,
                    crossAxisAlignment: WrapCrossAlignment.center,
                    children: [
                      Text(t, style: T.item, maxLines: 1, overflow: TextOverflow.ellipsis),
                      Tag(st, color: col),
                    ],
                  ),
                  const SizedBox(height: 2),
                  // all of it, however many lines: on a phone two cut Board on USB's line short
                  if (c?.key == 'ble' && App.I.m.pairingHint.isNotEmpty)
                    Text(App.I.m.pairingHint, style: T.meta.copyWith(color: C.amber))
                  else
                    Text(
                      up && upLine != null
                          ? upLine
                          : c?.target.isNotEmpty == true && up
                          ? (c.device.isEmpty ? c.target : '${c.title.split(' · ').first}  ·  ${c.target}')
                          : sub,
                      style: T.meta,
                    ),
                ],
              ),
            ),
            const SizedBox(width: 10),
            Switch(
              value: on,
              onChanged: !enabled
                  ? null
                  : (v) async {
                      if (v && t.contains('Bluetooth')) {
                        if (s.bleId.isEmpty) {
                          if (!await _pickBle()) return;
                        } else if (!await blePermission()) {
                          // the board picked: found and linked with Android's Nearby devices
                          // permission, asked for here
                          App.I.m.toast(_noNearby);
                          return;
                        }
                        if (!mounted) return;
                      }
                      setState(() => f(v));
                      await s.save();
                      // USB off: its port released now, not after a pick in flight
                      if (!v && t == 'Board on USB') return App.I.releaseUsb();
                      await App.I.pick();
                    },
            ),
          ],
        ),
      ),
    );
  }

  /// Theme [i] on the whole app at once, kept for the next launch; on the linked Recon too while
  /// the app follows it (theme_picker.dart).
  void _pickTheme(int i) => pickAppTheme(s, i);

  /// Your icon on the maps: a grid of them, the current one ringed.
  Future<void> _pickMe() async {
    if (await pickMeIcon(context) && mounted) setState(() {});
  }

  static const _noNearby = 'the app needs Nearby devices (Bluetooth) to find boards: allow it in Android settings';

  /// Scan for OUI-SPY boards over Bluetooth and pick one; false if none was picked.
  Future<bool> _pickBle() async {
    if (!await blePermission()) {
      App.I.m.toast(_noNearby);
      return false;
    }
    // a desktop's first use: macOS asks for Bluetooth, and the answer can take a while
    final st = await bleStatus(wait: desktopApp ? const Duration(seconds: 30) : const Duration(seconds: 3));
    if (st != BleStatus.ready) {
      // Linux (BlueZ): no prompt to wait for; what stands in the way is the system's
      final linux = deskBuild && !deskMac;
      App.I.m.toast(switch (st) {
        BleStatus.poweredOff => 'turn Bluetooth on first',
        BleStatus.unauthorized when linux => "BlueZ refused this user: allow it in the system's Bluetooth policy (/etc/dbus-1/system.d/bluetooth.conf; on some systems the bluetooth group)",
        BleStatus.unauthorized => desktopApp ? 'allow Bluetooth for OUI SPY in System Settings: Privacy & Security, Bluetooth' : 'allow Bluetooth for the app (Android asks once)',
        BleStatus.locationServicesDisabled => 'Android needs location on to scan for Bluetooth boards',
        _ when linux => 'no Bluetooth here: no adapter, or the bluetooth service (bluetoothd) is not running',
        _ => 'Bluetooth is not available here',
      });
      if (st != BleStatus.unauthorized || linux) return false;
    }
    if (!mounted) return false;
    final near = scanBoards(); // (one scan, however often the sheet is laid out again)
    final pick = await showSheet<BleBoard>(
      context: context,
      builder: (c) => SafeArea(
        child: FutureBuilder<List<BleBoard>>(
          future: near,
          builder: (c, snap) => ListView(
            shrinkWrap: true,
            children: [
              Padding(
                padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
                child: Text('BOARDS NEARBY', style: T.label),
              ),
              if (!snap.hasData)
                const Padding(
                  padding: EdgeInsets.all(24),
                  child: Center(child: CircularProgressIndicator()),
                )
              else if (snap.data!.isEmpty)
                Padding(
                  padding: const EdgeInsets.fromLTRB(16, 8, 16, 20),
                  child: Text('No OUI-SPY board is advertising the Bluetooth console. It needs firmware with the BLE link (OUI-SPY or OUI SPY Recon).', style: T.meta),
                )
              else ...[
                for (final b in snap.data!)
                  // a board with its name hidden: the name it had when it was picked, if it is this one
                  if (b.hidden && b.id == s.bleId && s.bleName.isNotEmpty ? s.bleName : b.name case final name)
                    ListTile(
                      leading: const IconTile(Ph.bluetooth, C.violet),
                      title: Text(name),
                      subtitle: Text(b.hidden && name != hiddenBoardName ? '${b.id}  ·  name hidden' : b.id, style: T.code),
                      trailing: Text('${b.rssi} dBm', style: T.code.copyWith(color: C.rssi(b.rssi))),
                      onTap: () => Navigator.pop(c, BleBoard(b.id, name, b.rssi, hidden: b.hidden)),
                    ),
                if (snap.data!.any((b) => b.hidden && b.id != s.bleId))
                  Padding(
                    padding: const EdgeInsets.fromLTRB(16, 4, 16, 16),
                    child: Text(
                      'A board with its name hidden has a phone paired with it already. To pair this one with yours, show its name: on a Recon, SETTINGS > PHONE > NAME IN SCANS; an OUI SPY shows it for 3 minutes after it powers up.',
                      style: T.meta,
                    ),
                  ),
              ],
            ],
          ),
        ),
      ),
    );
    if (pick == null) return false;
    s.bleId = pick.id; // this board, until another is picked
    s.bleName = pick.name;
    return true;
  }

  Future<void> _apply() async {
    final h = host.text.trim(), p = int.tryParse(port.text.trim()) ?? 5077;
    final moved = h != s.host || p != s.port; // another dashboard: its data is not this one's
    s.host = h;
    s.port = p;
    s.token = token.text.trim();
    await s.save();
    // only the dashboard's host and token changed: restart it alone (the board on USB or
    // Bluetooth keeps its link and its data), then let pick() match the rest to the settings
    if (s.useDash) {
      if (moved) App.I.m.clearData();
      await App.I.dash.start();
    }
    await App.I.pick();
    if (mounted) App.I.m.toast('reconnecting');
  }

  // Over-the-air app updates: signed releases on GitHub only (updater.dart).
  Future<void> _checkUpdate() async {
    final r = await Updater.I.check();
    // an iPhone installs nothing itself: the tile names what was found, and its tap opens the
    // release's page (no dialog in between)
    if (Updater.iphone) return;
    final how = Updater.desktop
        ? 'The app downloads it, checks it, quits, swaps itself for the new version and opens again.'
        : 'Android shows its installer once the download checks out; the app restarts on the new version.';
    if (r != null && mounted && await confirm(context, 'Install ${r.version}?', 'A signed release from GitHub (${Updater.repo}). $how', yes: 'Install', color: C.accent)) {
      await Updater.I.install(r);
    }
  }

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    // the dashboard's own link, not the sum of every connection: a Recon on Bluetooth is not
    // the dashboard being connected
    final dc = m.conn('dash');
    final (String link, Color lc) = !s.useDash
        ? ('Off', C.muted)
        : switch (dc.link) {
            Link.up => ('Connected', C.green),
            Link.connecting => ('Connecting', C.amber),
            Link.refused => ('Refused', C.red),
            Link.off => ('Not connected', C.red),
          };
    return ReconPage(
      maxWidth: deskPageW,
      title: 'Settings',
      actions: const [],

      // built again when what it shows of the model changes ([_modelSig]), not with every line
      // a connected Recon sends: the whole page built again several times a second made
      // scrolling it stutter
      body: SelectBuilder<String>(
        listenable: m,
        select: () => _modelSig(m),
        builder: (context) => ListView(
          padding: const EdgeInsets.only(bottom: 40),
          children: [
            if (_carFirst) _car(),
            const SectionHead('Connections'),
            Group(
              // the board over Bluetooth first, then the board on USB, then the dashboard (the
              // user, 2026-12-07), as the header lists the live ones (Model.listOrder)
              children: [
                _conn(
                  Ph.bluetooth,
                  'Board over Bluetooth',
                  s.useBle,
                  m.conns['ble'],
                  !bleHere
                      ? 'Boards link over Bluetooth to the phone, the Mac app or the Linux app; on $thisMachine plug the board in (Board on USB)'
                      : s.bleId.isEmpty
                      ? (desktopApp
                            ? 'Pick a board. A Recon takes one link at a time: $theMachine finds it while the phone is off its link'
                            : 'Pick a board: it needs the Bluetooth console in its firmware')
                      : '${s.bleName.isEmpty ? s.bleId : s.bleName}  ·  tap to pick another${bleByPick ? '  ·  links only when you switch it on or pick it, never by itself' : ''}',
                  (v) => s.useBle = v,
                  enabled: bleHere,
                  onTap: () async {
                    if (await _pickBle()) {
                      s.useBle = true;
                      await s.save();
                      await App.I.pick();
                      if (mounted) setState(() {});
                    }
                  },
                ),
                // the Mac: a board's console (a Recon's S3, or an OUI SPY) on the Mac's USB,
                // while the phone keeps its Bluetooth link; it holds the port while on
                _conn(
                  Ph.usb,
                  'Board on USB',
                  s.useUsb,
                  m.conns['usb'],
                  !usbHere
                      ? usbNotOnIphone
                      : !desktopApp
                      ? 'An OUI-SPY or Recon plugged into $theMachine${machineName == 'phone' ? ' (USB OTG)' : ''}: $theMachine is the dashboard'
                      : s.useUsb && (MacUsb.I?.letGone ?? false)
                      ? '${MacUsb.I!.letGoKey.isEmpty ? 'Let go' : 'Let go of ${_letGoName()}'}: no port is held or opened, so a flash or the MCP bridge can have it. Take it back under Boards on USB'
                      : s.useUsb && !(m.conns['usb']?.up ?? false) && (MacUsb.I?.status.isNotEmpty ?? false)
                      ? 'A Recon or an OUI SPY on $thisMachine\'s USB: ${MacUsb.I!.status}. While on, the app holds the port of the board it uses; let go of it under Boards on USB for a flash or the MCP bridge'
                      : 'A Recon or an OUI SPY plugged into $thisMachine, with the phone on Bluetooth at the same time. While on, the app holds the board\'s USB port, so flashing and the MCP bridge cannot open it; let go of it under Boards on USB, or switch this off',
                  (v) => s.useUsb = v,
                  // a computer: which board on USB, by its name, and its MAC
                  upLine: desktopApp ? _usbUpLine(m.conns['usb']) : null,
                  idle: desktopApp && (MacUsb.I?.letGone ?? false) ? ('Let go', C.amber) : null,
                  enabled: usbHere,
                  offTag: 'Not on iPhone',
                ),
                // the Mac app is the dashboard: it reads no other
                if (!desktopApp) _conn(Ph.hardDrives, 'Dashboard', s.useDash, m.conn('dash'), 'The home dashboard, found on this network or at the host below', (v) => s.useDash = v),
              ],
            ),
            Padding(
              padding: const EdgeInsets.fromLTRB(20, 0, 20, 4),
              child: Text(
                desktopApp
                    ? '${thisApp[0].toUpperCase()}${thisApp.substring(1)} is the dashboard: what the boards hear, and the names, groups, notes and marks, are kept on $thisMachine.'
                    : 'Any mix runs at once and feeds one picture. Names, groups, notes and marks go to the dashboard while it is connected, so the web dashboard and the Tab5 see them; otherwise they are kept on $theMachine.',
                style: T.meta.copyWith(height: 1.4),
              ),
            ),
            // a computer: every board on its USB, and which one the app uses (while Board on USB is on)
            if (desktopApp && s.useUsb && MacUsb.I != null) const UsbBoards(key: ValueKey('settings-usb-boards')),
            // the PIN the board linked here pairs with, a Recon's or an OUI SPY's
            const PairingPinSettings(key: ValueKey('settings-pairing-pin')),
            _reconGps(),
            _reconScreen(),
            _reconWifi(),
            _mcp(),
            // the connectors on this machine, in place: ATAK, then Home Assistant (their details
            // while each is on); keyed, so a group above coming or going keeps what they hold
            const AtakSettings(key: ValueKey('settings-atak')),
            const HomeAssistantSettings(key: ValueKey('settings-home-assistant')),
            // the home dashboard's address and token: a phone's (the Mac app is the dashboard)
            if (!desktopApp) ...[
            SectionHead(
              'Dashboard',
              trailing: Row(
                children: [
                  Dot(lc, size: 7),
                  const SizedBox(width: 6),
                  Text(link, style: T.meta.copyWith(color: lc)),
                ],
              ),
            ),
            Panel(
              margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  if (dc.target.isNotEmpty) ...[
                    Row(
                      children: [
                        const Icon(Ph.hardDrives, size: 16, color: C.muted),
                        const SizedBox(width: 8),
                        Expanded(
                          child: Text(dc.target.replaceFirst(RegExp(r'^https?://'), ''), style: T.code.copyWith(color: C.text, fontSize: 13)),
                        ),
                        if (dc.mode.isNotEmpty && dc.mode != 'live') Tag(dc.mode, color: C.amber),
                      ],
                    ),
                    if (dc.lastError.isNotEmpty && !dc.up) ...[const SizedBox(height: 6), Text(dc.lastError, style: T.meta.copyWith(color: C.red))],
                    const SizedBox(height: 14),
                  ],
                  TextField(
                    controller: host,
                    style: T.row,
                    decoration: const InputDecoration(labelText: 'Host', hintText: 'Blank finds it on this network'),
                  ),
                  const SizedBox(height: 10),
                  Row(
                    children: [
                      SizedBox(
                        width: 100,
                        child: TextField(
                          controller: port,
                          style: T.row,
                          keyboardType: TextInputType.number,
                          decoration: const InputDecoration(labelText: 'Port'),
                        ),
                      ),
                      const SizedBox(width: 10),
                      Expanded(
                        child: TextField(
                          controller: token,
                          style: T.row,
                          obscureText: !showToken,
                          decoration: InputDecoration(
                            labelText: 'Access token',
                            suffixIcon: IconButton(
                              icon: Icon(showToken ? Ph.eyeSlash : Ph.eye, color: C.muted, size: 19),
                              onPressed: () => setState(() => showToken = !showToken),
                            ),
                          ),
                        ),
                      ),
                    ],
                  ),
                  const SizedBox(height: 8),
                  Text('Home networks the dashboard trusts need no token. Tailscale or any other network needs the one in home-dashboard/access_token.', style: T.meta.copyWith(height: 1.4)),
                  const SecretsNote(),
                  const SizedBox(height: 14),
                  Row(
                    children: [
                      Expanded(
                        child: Btn('Connect', icon: Ph.plugs, kind: BtnKind.filled, expand: true, onTap: _apply),
                      ),
                      const SizedBox(width: 8),
                      Expanded(
                        child: Btn(scanning ? 'Searching' : 'Find on network', icon: Ph.magnifyingGlass, expand: true, onTap: scanning ? null : _scan),
                      ),
                    ],
                  ),
                  if (found != null) ...[
                    const SizedBox(height: 10),
                    if (found!.isEmpty) Text('Nothing on this network announces a dashboard.', style: T.meta.copyWith(color: C.amber)),
                    for (final f in found!)
                      ListTile(
                        contentPadding: EdgeInsets.zero,
                        leading: IconTile(Ph.hardDrives, C.accent),
                        title: Text(f.name),
                        subtitle: Text('${f.host}:${f.port}', style: T.code),
                        trailing: const Icon(Ph.caretRight, size: 16, color: C.faint),
                        onTap: () {
                          host.text = f.host;
                          port.text = '${f.port}';
                          _apply();
                        },
                      ),
                  ],
                ],
              ),
            ),
            ],
            Group(
              title: 'Alerts on $thisMachine',
              children: [
                _sw(Ph.bell, 'Notifications', 'One for each alert', s.notify, (v) => s.notify = v),
                // a computer has nothing to vibrate: there, greyed out
                _sw(Ph.vibrate, 'Vibrate', deskBuild ? 'A $deskName has nothing to vibrate' : 'Buzz on an alert', s.vibrate, (v) => s.vibrate = v, off: deskBuild),
                Tile(
                  icon: s.alertSound ? Ph.speakerHigh : Ph.speakerX,
                  color: s.alertSound && !m.muteAll ? C.accent : C.muted,
                  title: 'Sound',
                  subtitle: Text(_soundSummary(), style: T.meta),
                  onTap: () => _open(const SoundView()),
                ),
                _sw(Ph.speakerSlash, 'Silence everything', 'No banner, buzz or notification', m.muteAll, (v) => m.setMuteAll(v)),
              ],
            ),
            if (m.muted.isNotEmpty)
              Group(
                title: 'Muted devices',
                children: [
                  for (final mac in m.muted)
                    Tile(
                      icon: Ph.bellSlash,
                      title: m.labelOf(mac),
                      subtitle: Text(mac, style: T.code),
                      trailing: TextButton(
                        onPressed: () {
                          m.toggleMute(mac);
                          s.muted = m.muted;
                          s.save();
                        },
                        child: Text(
                          'Unmute',
                          style: TextStyle(color: C.accent, fontWeight: FontWeight.w600),
                        ),
                      ),
                    ),
                ],
              ),
            // following us, or staying around: how sure, which fixed nodes, the devices called mine
            const FollowSettings(),
            // the home dashboard's connectors, in place: Meshtastic's page, MQTT, the TAK server,
            // Reticulum and the dashboard's history (connectors_view.dart)
            const DashboardConnectors(key: ValueKey('settings-dashboard-connectors')),
            Group(
              title: 'Map',
              children: [
                KV('Layer', s.tileLayer, monoValue: true),
                Tile(
                  icon: Ph.userCircle,
                  color: C.me,
                  title: 'Your icon',
                  subtitle: Text('You and your Recon on the maps: ${meIcons[meIconId(s.meIcon)]!.$1}', style: T.meta),
                  trailing: MeBadge(icon: s.meIcon, size: 30),
                  onTap: _pickMe,
                ),
                Tile(
                  icon: Ph.graph,
                  color: C.accent,
                  title: 'Node icon',
                  subtitle: Text('Every other node on the maps: ${meIcons[nodeIconId(s.nodeIcon)]!.$1}. Tap a node on the map to give it its own.', style: T.meta),
                  trailing: NodeBadge(C.accent, icon: s.nodeIcon, size: 30),
                  onTap: () async {
                    if (await pickNodeIcon(context) && mounted) setState(() {});
                  },
                ),
                Tile(
                  icon: Ph.timer,
                  color: C.hot,
                  title: 'Drone stale-out',
                  subtitle: Text('A drone, and its track, stays on the maps while heard within this long; after it, only History shows it.', style: T.meta),
                ),
                Padding(
                  padding: const EdgeInsets.fromLTRB(12, 0, 12, 10),
                  child: Seg<int>(
                    items: const [(30, '30 s'), (60, '1 min'), (120, '2 min'), (300, '5 min'), (600, '10 min'), (1800, '30 min')],
                    value: s.droneStaleS,
                    color: C.hot,
                    onChanged: (v) async {
                      setState(() => s.droneStaleS = v);
                      await s.save();
                      App.I.m.changed();
                    },
                  ),
                ),
                // an area's map, for this app and for the Recon's card; those that are saved; and the card
                // in the Recon's slot, formatted by the Recon
                const MapMakerTile(),
                const SavedMapsTile(),
                const ReconCardTile(),
                KV('Saved tiles', cache == null ? '...' : '${cache!.$1} tiles, ${(cache!.$2 / 1048576).toStringAsFixed(1)} MB'),
                _sw(Ph.cloudArrowDown, 'Fetch new tiles', 'Straight from the free map provider. Off: saved tiles only.', s.tilesOnline, (v) => s.tilesOnline = v),
                _sw(
                  Ph.hardDrives,
                  'Tiles from the dashboard',
                  'Use the dashboard as an offline map supply: tiles it has saved come from it, the rest from the provider. Off: the app never asks the dashboard for maps.',
                  s.tilesFromDash,
                  (v) => s.tilesFromDash = v,
                ),
                Tile(
                  icon: Ph.broom,
                  color: C.red,
                  title: 'Clear all data',
                  titleColor: C.red,
                  onTap: () => clearAllDataAsk(context),
                ),
                Tile(
                  icon: Ph.trash,
                  color: C.red,
                  title: 'Clear saved tiles',
                  titleColor: C.red,
                  onTap: () async {
                    if (await confirm(context, 'Clear saved tiles?', 'The map fetches them again as you look around. Saved maps stay.', yes: 'Clear')) {
                      await TileCache.I.clear();
                      _usage();
                    }
                  },
                ),
              ],
            ),
            Group(
              title: 'Triangulation',
              children: [
                Tile(
                  icon: Ph.crosshair,
                  color: C.green,
                  title: 'Model and calibrations',
                  subtitle: Text('How signal turns into distance, per-node offsets, calibrated devices', style: T.meta),
                  onTap: () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => const TriView())),
                ),
              ],
            ),
            Group(
              title: 'Remote ID',
              children: [
                ListenableBuilder(
                  listenable: RidLookup.I,
                  builder: (_, _) =>
                      _sw(Ph.identificationCard, 'Look up drone serials in the FAA registry', 'Make and model the moment a serial is heard', RidLookup.I.faaLookup, (v) => setFaaLookupEverywhere(v)),
                ),
              ],
            ),
            // the table that names makers and Bluetooth numbers: its counts and date, and Update
            // (vendor_table.dart)
            const VendorTableSettings(key: ValueKey('settings-vendor-table')),
            // the Recon's twelve screen themes, here in place: a tap puts one on the whole app
            Group(
              title: 'Theme',
              children: [
                Padding(
                  padding: const EdgeInsets.fromLTRB(12, 12, 12, 12),
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.stretch,
                    children: [
                      ValueListenableBuilder<int>(
                        valueListenable: reconTheme,
                        builder: (_, picked, _) => ThemePicker(picked: picked, onPick: _pickTheme),
                      ),
                      const SizedBox(height: 10),
                      Text('As on the Recon: lines and what is lit in the first colour, names in the second. Alerts, detections and the maps keep their own colours.', style: T.meta),
                    ],
                  ),
                ),
                // the linked Recon's theme on the app: asked now, and followed as it changes
                _sw(Ph.palette, 'Follow the Recon', 'The linked Recon\'s theme on the app, and one picked here on the Recon', s.themeFollow, (v) {
                  s.themeFollow = v;
                  if (v) unawaited(askReconTheme());
                }),
              ],
            ),
            if (!_carFirst) _car(),
            Group(
              title: 'App',
              children: [
                const KV('Version', '$appVersion ($appBuild)', monoValue: true),
                ListenableBuilder(
                  listenable: Updater.I,
                  builder: (_, _) => Tile(
                    icon: Ph.arrowsClockwise,
                    color: C.accent,
                    title: Updater.I.found == null ? 'Check for update' : '${Updater.iphone ? 'Get' : 'Install'} ${Updater.I.found!.version}',
                    subtitle: Updater.I.state.isEmpty
                        ? null
                        : Text(Updater.I.state, style: T.meta.copyWith(color: Updater.I.found != null ? C.green : (Updater.I.state.startsWith('refused') ? C.red : C.amber))),
                    onTap: Updater.I.found != null ? () => Updater.I.install(Updater.I.found!) : _checkUpdate,
                  ),
                ),
                _sw(Ph.clockClockwise, 'Look for updates at launch', Updater.iphone ? 'Signed releases only: a new one shows here, and its page has the .ipa' : 'Signed releases only, checked before they install', Updater.I.auto, (v) {
                  Updater.I.auto = v;
                  Updater.I.save();
                }),
                const KV('Updates from', 'github.com/${Updater.repo}', monoValue: true, icon: Ph.githubLogo),
                // the last thing: a row to the thanks and credits, on their own page (credits.dart)
                const CreditsEntry(),
              ],
            ),
          ],
        ),
      ),
    );
  }

  // on a car's radio, or with car mode on, its part comes first: nobody is to look for the switch
  late final _carFirst = CarScreen.I.on || CarScreen.I.facts.radio(cable: App.I.onCable);

  /// Car mode (car_view.dart), off until it is switched on here or on the Recon; beside a phone's own
  /// switch the linked Recon's, which a car's radio goes by (car_mode.dart).
  Widget _car() => ListenableBuilder(
    listenable: Listenable.merge([CarScreen.I, Board.reconCarMode, Board.I]),
    builder: (context, _) {
      final its = Board.I.family == BoardFamily.recon && !CarScreen.I.facts.radio(cable: App.I.onCable) ? Board.reconCarMode.value : null;
      return Group(
        title: 'Car',
        icon: Ph.steeringWheel,
        children: [
          _sw(Ph.steeringWheel, 'Car mode', 'This screen as a car\'s: big keys, the wardrive map, the live detections', CarScreen.I.on, (v) {
            pickCarMode(s, v, cable: App.I.onCable);
          }),
          if (its != null) _sw(Ph.plug, 'Car mode on the Recon', 'A car\'s radio it is plugged into opens the app in car mode', its, pickReconCarMode),
          // what this radio really is, for whoever is asked why something does not go on it
          if (CarScreen.I.on && CarScreen.I.facts.says.isNotEmpty) KV('This $machineName', CarScreen.I.facts.says, monoValue: true, icon: Ph.info),
          // a phone's other way onto a car's screen
          if (defaultTargetPlatform == TargetPlatform.android && !CarScreen.I.cast && !CarScreen.I.facts.tv &&
              !CarScreen.I.facts.radio(cable: App.I.onCable))
            const AutoSetupTile(),
          // the Mac and Linux apps put the phone app on a phone by cable, as the car wants it (add_to_car.dart)
          if (Updater.desktop) const AddToCarTile(),
          // Flutter's older way of drawing. Where the newer one crashes the app or stays black it is on by itself
          // (Drawing.kt), on a phone too: there it is here to be switched off again
          if (CarScreen.I.facts.simple case final simple? when simple || CarScreen.I.on)
            _sw(Ph.paintBrush, 'Simple drawing', 'For a picture that flickers, has holes or stays black. The app opens again', _simple ?? simple, _drawSimply),
        ],
      );
    },
  );

  /// Where the Recon's position comes from: this phone's GPS, its own receiver, or its own
  /// while it has a fix and the phone's otherwise (recon_gps.dart).
  Widget _reconGps() => ListenableBuilder(
    // the Board too: the TLM (every 5 s) says what the Recon uses and what its own GPS hears
    listenable: Listenable.merge([ReconGps.I, Board.I]),
    builder: (context, _) {
      final g = ReconGps.I;
      final uses = g.reconUses;
      // an OUI SPY (the OUI SPY build of the Recon's firmware) has no GPS of its own: it always
      // takes the phone's, so the Recon's choices are greyed out and take no taps
      final oui = Board.I.local && Board.I.ouiSpy;
      final (String now, Color nc) = oui
          ? (uses == 'phone' ? 'OUI SPY on $machineName GPS (it has no GPS of its own)' : 'OUI SPY: no GPS of its own, $theMachine\'s goes to it', uses == 'phone' ? C.accent : C.muted)
          : !g.wants && uses.isEmpty
          ? ('No Recon connected', C.muted)
          : switch (uses) {
              'phone' => (deskBuild ? 'Recon on $thisMachine\'s location' : 'Recon on $machineName GPS', C.accent),
              'onboard' => ('Recon on its own GPS', C.green),
              'none' => ('Recon has no fix', C.amber),
              _ => ('Recon connected', C.muted),
            };
      // its own receiver while it looks (satellites heard, best signal) or with a fix, when it is
      // set to use it; firmware before the TLM's "gon" says nothing here
      final ownWords = Board.I.ctl.gpsOnbWords;
      final own = oui || uses.isEmpty || s.reconGps == 'phone' || ownWords.isEmpty
          ? ''
          : uses == 'onboard'
          ? ownWords
          : 'its own GPS: $ownWords';
      Widget opt(String v, String t, String sub) => Tile(
        off: oui,
        icon: s.reconGps == v ? Ph.checkCircle : Ph.circle,
        color: s.reconGps == v ? C.accent : C.muted,
        title: t,
        subtitle: Text(sub, style: T.meta),
        onTap: () {
          setState(() => s.reconGps = v);
          s.save();
        },
      );
      return Group(
        title: 'Recon GPS',
        children: [
          opt('phone', deskBuild ? '$machineCap location' : '$machineCap GPS', "${thisMachine[0].toUpperCase()}${thisMachine.substring(1)}'s location goes to the Recon once a second while it is connected"),
          opt('onboard', 'Onboard GPS', "The Recon's own GPS module only; nothing is sent"),
          opt('auto', 'Automatic', "The Recon's own GPS while it has a fix, else $thisMachine's (a Recon with no module uses ${deskBuild ? 'it' : theMachine})"),
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 4, 16, 10),
            child: Row(
              children: [
                Dot(nc, size: 7),
                const SizedBox(width: 8),
                Expanded(
                  child: Text(
                    [now, if (own.isNotEmpty) own, if (g.info.isNotEmpty) g.info].join('  ·  '),
                    style: T.meta.copyWith(color: nc),
                  ),
                ),
              ],
            ),
          ),
        ],
      );
    },
  );

  /// The Recon's screen brightness (100, 70, 45, 25, 12 %) and BATTERY SAVE (its screen 25 % at most,
  /// its front and back lights off; scans and notices as they were), as SETTINGS > BRIGHT and SAVER
  /// on the Recon. What it says comes back as `OK screen ...` (Board.reconScreen), asked on show.
  static int _screenAskMs = 0;
  Widget _reconScreen() => ListenableBuilder(
    listenable: Listenable.merge([Board.I, Board.reconScreen]),
    builder: (context, _) {
      final b = Board.I;
      final on = b.family == BoardFamily.recon;
      final st = Board.reconScreen.value;
      final nowMs = timeNow().millisecondsSinceEpoch;
      if (on && st == null && nowMs - _screenAskMs > 5000) {   // once in 5 s until it answers
        _screenAskMs = nowMs;
        unawaited(b.send(ReconCmd.screen));
      }
      final off = !on || st == null;
      return Group(
        title: 'Recon screen',
        children: [
          Tile(
            off: off,
            icon: Ph.sun,
            color: off ? C.muted : C.accent,
            title: 'Brightness',
            subtitle: Text(off ? (on ? 'Asking the Recon' : 'No Recon connected') : '${st.pct} %  ·  tap for the next step (100, 70, 45, 25, 12 %)', style: T.meta),
            onTap: off ? null : () => unawaited(b.send(ReconCmd.screenBright((st.level + 1) % 5))),
          ),
          Tile(
            off: off,
            icon: Ph.batteryHigh,
            color: off ? C.muted : (st.save ? C.green : C.muted),
            title: 'Battery save',
            subtitle: Text('Screen 25 % at most, front and back lights off; scans and alerts stay as they are', style: T.meta),
            trailing: Switch(
              value: !off && st.save,
              onChanged: off ? null : (x) => unawaited(b.send(ReconCmd.screenSave(x))),
            ),
          ),
        ],
      );
    },
  );

  /// The Recon's own Wi-Fi (FAA lookups, OTA), the same as the Board view's.
  Widget _reconWifi() => ListenableBuilder(
    listenable: Board.I,
    builder: (context, _) {
      final b = Board.I;
      final on = b.family == BoardFamily.recon;
      // an OUI SPY on the phone has no network of its own: these are there greyed out, no taps
      final oui = b.local && b.ouiSpy;
      final c = b.ctl;
      final what = oui
          ? 'The OUI SPY has no Wi-Fi network of its own: this is the Recon\'s.'
          : !on
          ? 'Connect a Recon ($boardLinks) to set its network.'
          : c.wifiErr.isNotEmpty
          ? c.wifiErr
          : c.wifiSsid == null
          ? 'Asking the Recon...'
          : c.wifiSsid!.isEmpty
          ? 'No network saved. The Recon uses it for FAA lookups.'
          : '${c.wifiSsid}  ·  ${c.wifiPass ? 'password saved' : 'open network'}';
      return Group(
        title: 'Recon Wi-Fi',
        children: [
          Tile(
            off: oui,
            icon: Ph.wifiHigh,
            color: on && (c.wifiSsid ?? '').isNotEmpty ? C.accent : C.muted,
            title: 'Network',
            subtitle: Text(what, style: T.meta.copyWith(color: c.wifiErr.isNotEmpty && on ? C.red : null)),
            trailing: const Icon(Ph.caretRight, size: 16, color: C.faint),
            onTap: on ? () => reconWifiSheet(context, b) : null,
          ),
        ],
      );
    },
  );

  /// MCP: the Recon's MCP switches and the model provider the MCP tab asks (mcp_settings_view.dart).
  Widget _mcp() => ListenableBuilder(
    listenable: Listenable.merge([McpAccess.I, McpSettings.I]),
    builder: (context, _) {
      final a = McpAccess.I;
      final p = McpSettings.I;
      final n = mcpGrants.where((g) => a.grants[g.key] ?? false).length;
      final (String recon, Color rc) = !a.on
          ? ('Off', C.silk)
          : a.granted('danger')
          ? ('On, $n of ${mcpGrants.length} granted, irreversible commands allowed', C.red)
          : ('On, $n of ${mcpGrants.length} granted', C.green);
      return Group(
        title: 'MCP',
        children: [
          Tile(
            icon: Ph.sparkle,
            color: a.on ? C.violet : C.muted,
            title: 'Model Context Protocol',
            subtitle: Text.rich(
              TextSpan(
                children: [
                  TextSpan(text: recon, style: TextStyle(color: rc)),
                  TextSpan(text: '  ·  ${p.ready ? p.summary : 'no model provider yet'}'),
                ],
              ),
              style: T.meta,
            ),
            onTap: () => _open(const McpSettingsView()),
          ),
        ],
      );
    },
  );

  void _open(Widget page) => Navigator.of(context).push(MaterialPageRoute(builder: (_) => page)).then((_) {
    if (mounted) setState(() {});
  });

  String _soundSummary() {
    if (App.I.m.muteAll) return 'Silenced';
    if (!s.alertSound) return 'Off';
    final ev = [s.sndHit, s.sndTracker, s.sndMesh, s.sndWatch, s.sndDrone, s.sndNodeDown, s.sndNodeUp];
    return '${ev.where((x) => x).length} of ${ev.length} events, volume ${s.volume}${s.proxBeep ? ', find-it beep' : ''}';
  }

  /// A switch row; [off]: greyed out, no taps (what this machine cannot do).
  Widget _sw(IconData i, String t, String sub, bool v, ValueChanged<bool> f, {bool off = false}) => Padding(
    padding: const EdgeInsets.fromLTRB(16, 6, 10, 6),
    child: Row(
      children: [
        IconTile(i, off ? C.off : (v ? C.accent : C.muted)),
        const SizedBox(width: 12),
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(t, style: off ? T.item.copyWith(color: C.off) : T.item),
              const SizedBox(height: 2),
              Text(sub, style: T.meta),
            ],
          ),
        ),
        const SizedBox(width: 10),
        Switch(
          value: v && !off,
          onChanged: off
              ? null
              : (x) {
                  setState(() => f(x));
                  s.save();
                  App.I.m.changed();
                },
        ),
      ],
    ),
  );
}
