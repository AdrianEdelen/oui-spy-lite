// Home Assistant (home_assistant.dart), in Settings itself: no page of its own (the user,
// 2026-11-27: "connectors should not be its own kindof menu. all that in main settings"). The
// switch, off by default, and how it is going; while it is on, the broker (its address, TLS, the
// login kept in secure storage, the topics), which kinds of detection go, Positions (off until
// asked for), what Home Assistant gets, and taking the device out of Home Assistant again.
import 'dart:async';

import 'package:flutter/material.dart';

import '../data/desk.dart' show thisMachine;
import '../data/home_assistant.dart';
import '../data/steady.dart';
import '../theme.dart';
import 'common.dart';
import 'secrets_note.dart';

/// How the connector is going, in a word or two and its color.
(String, Color) haStatus(HomeAssistant h) => switch (h.state) {
  HaState.off => ('Off', C.silk),
  HaState.setup => ('Set up the broker', C.amber),
  HaState.connecting => ('Connecting', C.amber),
  HaState.connected => ('Connected', C.green),
  HaState.refused => ('Refused', C.red),
  HaState.untrusted => ('Certificate not trusted', C.red),
  HaState.failed => ('Not connected', C.red),
};

/// How the connector is going, in a sentence: where, and why not.
String haStatusLine(HomeAssistant h, double now) {
  final at = '${h.host}:${h.port}${h.tls ? ' (TLS)' : ''}';
  final wait = (h.retryAt - now).ceil();
  final again = wait > 90 ? 'Trying again in ${(wait / 60).ceil()} minutes, or on Save.' : (wait > 0 ? 'Trying again in $wait s.' : 'Trying again.');
  return switch (h.state) {
    HaState.off => 'Off: nothing goes to Home Assistant.',
    HaState.setup => 'On, with no broker yet: type its address below.',
    HaState.connecting => 'Connecting to $at.',
    HaState.connected => 'Connected to $at. ${h.events} ${h.events == 1 ? 'event' : 'events'} sent${h.heldBack > 0 ? ', ${h.heldBack} held back by the rate limit' : ''}.',
    HaState.refused => 'Refused by $at: ${h.error}. $again',
    HaState.untrusted => 'Not connected to $at: its certificate is not one $thisMachine trusts. Trust it below only if this is your broker. $again',
    HaState.failed => 'Not connected: ${h.error}. $again',
  };
}

/// Asks before Positions goes on.
Future<bool> askHaPositions(BuildContext context) => _ask(
  context,
  'Send positions to Home Assistant?',
  'Positions go to your Home Assistant, and to anyone who can read your broker: where the nodes that heard a device were (or the '
      'device\'s fix), where drones and their pilots were, and where you were for FPV and rotor finds. Geofence crossings go too.',
  yes: 'Send positions',
  color: C.amber,
);

Future<bool> _ask(BuildContext context, String title, String body, {required String yes, required Color color}) async =>
    await showDialog<bool>(
      context: context,
      builder: (c) => AskBox(
        title: Text(title),
        content: Text(body, style: T.body),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(c, false),
            child: const Text('Cancel', style: TextStyle(color: C.muted)),
          ),
          TextButton(
            onPressed: () => Navigator.pop(c, true),
            child: Text(yes, style: TextStyle(color: color, fontWeight: FontWeight.w600)),
          ),
        ],
      ),
    ) ??
    false;

const _kindIcon = {'alerts': Ph.bellRinging, 'drones': Ph.drone, 'fpv': Ph.videoCamera, 'geofence': Ph.polygon, 'mesh': Ph.graph};

/// Home Assistant's part of Settings: kept while Settings is open, so a broker half typed in
/// survives a scroll away and back.
class HomeAssistantSettings extends StatefulWidget {
  const HomeAssistantSettings({super.key});
  @override
  State<HomeAssistantSettings> createState() => _HomeAssistantSettingsState();
}

class _HomeAssistantSettingsState extends State<HomeAssistantSettings> with AutomaticKeepAliveClientMixin {
  @override
  bool get wantKeepAlive => true;

  HomeAssistant get h => HomeAssistant.I;
  late final host = TextEditingController(text: h.host);
  late final port = TextEditingController(text: '${h.port}');
  late final user = TextEditingController(text: h.user);
  final pass = TextEditingController();
  late final prefix = TextEditingController(text: h.prefix);
  late final discovery = TextEditingController(text: h.discovery);
  late bool tls = h.tls;
  bool showPass = false, saving = false;
  Timer? _clock;

  @override
  void initState() {
    super.initState();
    // "trying again in 12 s" counts down
    _clock = Timer.periodic(const Duration(seconds: 1), (_) {
      if (mounted && h.retryAt > 0) setState(() {});
    });
  }

  @override
  void dispose() {
    _clock?.cancel();
    for (final c in [host, port, user, pass, prefix, discovery]) {
      c.dispose();
    }
    super.dispose();
  }

  double get _now => clockNow();

  Future<void> _save() async {
    FocusScope.of(context).unfocus();
    setState(() => saving = true);
    await h.setBroker(
      host: host.text,
      port: int.tryParse(port.text.trim()) ?? (tls ? 8883 : 1883),
      tls: tls,
      user: user.text,
      pass: pass.text.isEmpty ? null : pass.text,
      prefix: prefix.text,
      discovery: discovery.text,
    );
    if (!mounted) return;
    pass.clear();
    setState(() {
      saving = false;
      port.text = '${h.port}';
      prefix.text = h.prefix;
      discovery.text = h.discovery;
    });
  }

  Future<void> _forgetLogin() async {
    if (!await confirm(context, 'Forget the login?', 'The user name and password go from $thisMachine\'s secure storage. The connector then connects with none.', yes: 'Forget')) return;
    user.clear();
    pass.clear();
    await h.setBroker(host: h.host, port: h.port, tls: h.tls, user: '', pass: '', prefix: h.prefix, discovery: h.discovery);
  }

  Future<void> _remove() async {
    if (!await confirm(
      context,
      'Remove from Home Assistant?',
      'The device ${h.deviceName()} and its entities go from Home Assistant, and what the broker keeps for them is cleared. The connector switches off.',
      yes: 'Remove',
    )) {
      return;
    }
    await h.remove();
  }

  Widget _switch({
    required String id,
    required IconData icon,
    required String title,
    required String sub,
    required bool value,
    required ValueChanged<bool>? onChanged,
    Color? on, // its colour when on: the theme's accent unless given one
    Color? subColor,
    bool off = false,
  }) {
    final lit = on ?? C.accent;
    final row = Padding(
      padding: const EdgeInsets.fromLTRB(16, 9, 10, 9),
      child: Row(
        children: [
          IconTile(icon, off ? C.off : (value ? lit : C.muted), size: 34),
          const SizedBox(width: 12),
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text(title, style: off ? T.item.copyWith(color: C.off) : T.item),
                const SizedBox(height: 3),
                Text(sub, style: T.meta.copyWith(color: subColor, height: 1.35)),
              ],
            ),
          ),
          const SizedBox(width: 10),
          Switch(
            key: ValueKey('ha-switch-$id'),
            value: value && !off,
            onChanged: off ? null : onChanged,
            trackColor: WidgetStateProperty.resolveWith((st) => st.contains(WidgetState.selected) ? lit : C.panel2),
            trackOutlineColor: WidgetStateProperty.resolveWith((st) => st.contains(WidgetState.selected) ? lit : C.line2),
          ),
        ],
      ),
    );
    return off ? IgnorePointer(child: row) : row;
  }

  /// How the link is going, while on (off, the switch's own line says it).
  Widget _status() {
    final (_, c) = haStatus(h);
    return Padding(
      padding: const EdgeInsets.fromLTRB(16, 2, 16, 12),
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Padding(padding: const EdgeInsets.only(top: 5), child: Dot(c, size: 7)),
          const SizedBox(width: 9),
          Expanded(child: Text(haStatusLine(h, _now), style: T.meta.copyWith(color: C.soft, height: 1.4))),
        ],
      ),
    );
  }

  Widget _broker() => Panel(
    margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        TextField(
          key: const ValueKey('ha-host'),
          controller: host,
          style: T.row,
          keyboardType: TextInputType.url,
          autocorrect: false,
          decoration: const InputDecoration(labelText: 'Broker', hintText: 'homeassistant.local or its IP'),
        ),
        const SizedBox(height: 10),
        Row(
          children: [
            SizedBox(
              width: 104,
              child: TextField(
                key: const ValueKey('ha-port'),
                controller: port,
                style: T.row,
                keyboardType: TextInputType.number,
                decoration: const InputDecoration(labelText: 'Port'),
              ),
            ),
            const SizedBox(width: 12),
            Expanded(
              child: Row(
                children: [
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Text('TLS', style: T.item.copyWith(color: tls ? C.accent : null)),
                        Text(tls ? 'Encrypted, the certificate checked' : 'Plain MQTT: a home network or Tailscale', style: T.meta),
                      ],
                    ),
                  ),
                  Switch(
                    key: const ValueKey('ha-switch-tls'),
                    value: tls,
                    onChanged: (v) => setState(() {
                      tls = v;
                      // the usual ports follow, a port of your own stays
                      if (v && port.text.trim() == '1883') port.text = '8883';
                      if (!v && port.text.trim() == '8883') port.text = '1883';
                    }),
                  ),
                ],
              ),
            ),
          ],
        ),
        const SizedBox(height: 10),
        TextField(
          key: const ValueKey('ha-user'),
          controller: user,
          style: T.row,
          autocorrect: false,
          enableSuggestions: false,
          decoration: const InputDecoration(labelText: 'User name', hintText: 'None: a broker that takes anyone'),
        ),
        const SizedBox(height: 10),
        TextField(
          key: const ValueKey('ha-pass'),
          controller: pass,
          style: T.row,
          obscureText: !showPass,
          autocorrect: false,
          enableSuggestions: false,
          decoration: InputDecoration(
            labelText: 'Password',
            hintText: h.hasPassword ? 'Saved: type a new one to replace it' : 'None',
            suffixIcon: IconButton(
              icon: Icon(showPass ? Ph.eyeSlash : Ph.eye, color: C.muted, size: 19),
              onPressed: () => setState(() => showPass = !showPass),
            ),
          ),
        ),
        const SizedBox(height: 10),
        Row(
          children: [
            Expanded(
              child: TextField(
                key: const ValueKey('ha-prefix'),
                controller: prefix,
                style: T.code.copyWith(color: C.text, fontSize: 13.5),
                autocorrect: false,
                decoration: const InputDecoration(labelText: 'Topic prefix'),
              ),
            ),
            const SizedBox(width: 10),
            Expanded(
              child: TextField(
                key: const ValueKey('ha-discovery'),
                controller: discovery,
                style: T.code.copyWith(color: C.text, fontSize: 13.5),
                autocorrect: false,
                decoration: const InputDecoration(labelText: 'Discovery prefix'),
              ),
            ),
          ],
        ),
        const SizedBox(height: 8),
        Text(
          'The user name and password stay in secure storage on $thisMachine: never in the settings, a backup, an export or a log. '
          'Away from home, a Tailscale name or IP reaches it. Home Assistant\'s own broker (the Mosquitto add-on) takes a Home Assistant user. '
          'Discovery prefix: homeassistant, unless you changed it in Home Assistant.',
          style: T.meta.copyWith(height: 1.4),
        ),
        const SecretsNote(),
        const SizedBox(height: 12),
        // one under the other: side by side on a phone, their words did not fit
        Btn(saving ? 'Saving' : (h.on ? 'Save and connect' : 'Save'), icon: Ph.plugs, kind: BtnKind.filled, expand: true, onTap: saving ? null : _save),
        if (h.user.isNotEmpty || h.hasPassword) ...[
          const SizedBox(height: 8),
          Btn('Forget the login', icon: Ph.trash, expand: true, color: C.red, onTap: _forgetLogin),
        ],
        if (h.untrusted case final u?) ...[
          const SizedBox(height: 14),
          Text('The broker\'s certificate is not one $thisMachine trusts (one it made itself, say). Trust it only if this is your broker\'s:', style: T.meta.copyWith(color: C.amber, height: 1.4)),
          const SizedBox(height: 6),
          SelectableText(u.subject, style: T.code.copyWith(color: C.text)),
          const SizedBox(height: 4),
          SelectableText('SHA-256 ${u.sha256}', style: T.code.copyWith(color: C.soft, height: 1.4)),
          const SizedBox(height: 10),
          Btn('Trust this certificate', icon: Ph.sealCheck, color: C.amber, expand: true, onTap: h.trustCertificate),
        ],
        if (h.pin.isNotEmpty && h.untrusted == null) ...[
          const SizedBox(height: 10),
          Text('Trusted by hand: the certificate with SHA-256 ${h.pin}', style: T.meta.copyWith(height: 1.4)),
        ],
      ],
    ),
  );

  Widget _kinds() {
    final n = haKinds.where((k) => h.kindOn(k.key)).length;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SectionHead('What goes to Home Assistant', trailing: Text('$n of ${haKinds.length}', style: T.meta.copyWith(color: n > 0 ? C.soft : null))),
        Group(
          children: [
            for (final k in haKinds)
              _switch(
                id: k.key,
                icon: _kindIcon[k.key] ?? Ph.check,
                title: k.label,
                sub: k.key == 'geofence' && !h.positions ? '${k.what}: switch Positions on for it.' : k.what,
                value: h.kinds.contains(k.key),
                off: k.key == 'geofence' && !h.positions,
                onChanged: (v) => h.setKind(k.key, v),
              ),
          ],
        ),
        _note('Never the wardrive: no sightings, networks, counts or tracks. A device goes only as an alert, as it alerts in the app (a device you muted does not), and a watched one however it was heard.'),
      ],
    );
  }

  Widget _positions() => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      const SectionHead('Positions to Home Assistant'),
      Group(
        edge: h.positions ? C.amber : null,
        children: [
          _switch(
            id: 'positions',
            icon: Ph.mapPin,
            title: 'Positions',
            sub: h.positions
                ? 'On: latitude and longitude go with each detection (the node that heard it, or its fix), drone (and its pilot), FPV and rotor find, and geofence crossings go.'
                : 'Off: no latitude or longitude of anything goes, in any message, and no geofence crossing.',
            value: h.positions,
            on: C.amber,
            onChanged: (v) async {
              if (v && !await askHaPositions(context)) return;
              await h.setPositions(v);
            },
          ),
        ],
      ),
    ],
  );

  Widget _entities() {
    String names(String component) => [
      for (final e in haEntities)
        if (e.component == component && h.wants(e)) e.name,
    ].join(', ');
    final ev = names('event'), bin = names('binary_sensor'), sen = names('sensor');
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        const SectionHead('In Home Assistant'),
        Group(
          children: [
            Tile(icon: Ph.houseLine, color: C.accent, title: h.deviceName(), subtitle: Text('The device, with every entity under it', style: T.meta)),
            Tile(icon: Ph.lightning, title: 'Events', subtitle: Text(ev.isEmpty ? 'None' : '$ev: each fires on a new one, its details as attributes', style: T.meta.copyWith(height: 1.35))),
            Tile(icon: Ph.toggleRight, title: 'Binary sensors', subtitle: Text(bin, style: T.meta.copyWith(height: 1.35))),
            Tile(icon: Ph.gauge, title: 'Sensors', subtitle: Text(sen, style: T.meta.copyWith(height: 1.35))),
            Tile(
              icon: Ph.hash,
              title: 'Topics',
              subtitle: SelectableText('${h.base}/...\n${h.discovery}/<kind>/ouispy_${h.id}/.../config', style: T.code.copyWith(height: 1.45)),
            ),
            Tile(
              icon: Ph.trash,
              color: h.connected ? C.red : C.muted,
              title: 'Remove from Home Assistant',
              titleColor: h.connected ? C.red : null,
              subtitle: Text(
                h.connected ? 'The device and its entities go from Home Assistant; the connector switches off' : 'Needs the broker connected',
                style: T.meta,
              ),
              onTap: h.connected ? _remove : null,
            ),
          ],
        ),
        _note(
          'Rate limits: a device, drone or FPV channel goes as an event once in 5 minutes at most, and $haBurst events at once at most, then one every '
          '${haRefillS.round()} seconds; the states go when they change, ${haStateGapS.round()} seconds apart at most. An event made while the broker is '
          'out of reach goes when it is back, if it is under a minute old.',
        ),
      ],
    );
  }

  Widget _note(String t) => Padding(
    padding: const EdgeInsets.fromLTRB(20, 0, 20, 4),
    child: Text(t, style: T.meta.copyWith(height: 1.4)),
  );

  @override
  Widget build(BuildContext context) {
    super.build(context);
    return ListenableBuilder(
      listenable: h,
      builder: (context, _) {
        final (word, c) = haStatus(h);
        return Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            SectionHead(
              'Home Assistant',
              trailing: Row(
                children: [
                  Dot(c, size: 7),
                  const SizedBox(width: 6),
                  Text(word, style: T.meta.copyWith(color: c)),
                ],
              ),
            ),
            Group(
              children: [
                _switch(
                  id: 'on',
                  icon: Ph.houseLine,
                  title: 'Send to Home Assistant',
                  sub: h.on ? 'On: the kinds switched on below go to Home Assistant as they happen.' : 'Off: nothing leaves $thisMachine for Home Assistant.',
                  value: h.on,
                  on: C.green,
                  onChanged: h.loaded ? h.setOn : null,
                ),
                if (h.on) _status(),
              ],
            ),
            _note(
              'Detections, drones and FPV video as entities in your Home Assistant, for its automations to act on. They go over MQTT to the '
              'broker your Home Assistant uses, and its MQTT discovery sets them up by themselves, under one device: ${h.deviceName()}.',
            ),
            // the rest while it is on: off, Settings stays short
            if (h.on) ...[
              const SectionHead('Home Assistant broker'),
              _broker(),
              _kinds(),
              _positions(),
              _entities(),
            ],
          ],
        );
      },
    );
  }
}
