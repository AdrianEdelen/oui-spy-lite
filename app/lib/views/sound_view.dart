// SOUND: the Tab5's SOUND page on the phone. Which events make a sound, a test of each,
// the volume, the find-it beep and the motion tracker's sound, and whether the alert tones sound
// on silent too (Android: at the alarm's volume). Silence all (Alerts, Settings) overrides the lot.
import 'package:flutter/foundation.dart' show defaultTargetPlatform;
import 'package:flutter/material.dart';

import '../data/desk.dart' show deskBuild, deskName, theMachine;
import '../data/sounds.dart';
import '../main.dart';
import '../theme.dart';

class SoundView extends StatefulWidget {
  const SoundView({super.key});
  @override
  State<SoundView> createState() => _SoundViewState();
}

class _SoundViewState extends State<SoundView> {
  final s = App.I.s;
  bool? allowed;

  /// An Android phone: the one place a tone can sound on silent.
  static bool get _android => !deskBuild && defaultTargetPlatform == TargetPlatform.android;

  @override
  void initState() {
    super.initState();
    Sounds.I.notificationsAllowed().then((v) {
      if (mounted) setState(() => allowed = v);
    });
  }

  void _set(void Function() f) {
    setState(f);
    s.save();
    App.I.m.changed();
  }

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    return ReconPage(
      maxWidth: deskPageW,
      title: 'Sound',
      body: ListenableBuilder(
        listenable: m,
        builder: (context, _) {
          final live = s.alertSound && !m.muteAll;
          return ListView(
            padding: const EdgeInsets.only(bottom: 40),
            children: [
              if (m.muteAll)
                _note(
                  Ph.speakerSlash,
                  C.red,
                  'Silence all is on: nothing sounds, buzzes or notifies until it is off.',
                  action: Btn('Turn off', color: C.red, onTap: () => m.setMuteAll(false)),
                ),
              if (allowed == false)
                _note(
                  Ph.bellSlash,
                  C.amber,
                  'Android is blocking this app\'s notifications, and the sounds play through them. Allow notifications for OUI-SPY Recon in the system settings.',
                ),
              Group(
                children: [
                  _row(Ph.speakerHigh, 'All sounds', 'Off: nothing on this list sounds', s.alertSound, (v) => s.alertSound = v, master: true),
                  // Android plays an alarm's sound whatever the ringer says; an iPhone lets no app
                  // do that, and a computer plays the tones on its own speakers (sounds.dart alarmFor)
                  _row(
                    Ph.alarm,
                    'Sound on silent',
                    deskBuild
                        ? 'A $deskName plays the tones on its own speakers'
                        : !_android
                        ? 'An iPhone lets no app sound while it is on silent'
                        : 'Alert tones at the alarm volume: heard with $theMachine on silent or vibrate',
                    s.alarmSound,
                    (v) => s.alarmSound = v,
                    test: _android ? Sfx.hit : null,
                    enabled: live,
                    off: !_android,
                  ),
                ],
              ),
              Group(
                title: 'Events',
                children: [
                  _row(Ph.bellRinging, 'Signature hit', 'Anything the signatures catch: Axon, Flock, Meta and the rest', s.sndHit, (v) => s.sndHit = v, test: Sfx.hit, enabled: live),
                  _row(Ph.tag, 'Tracker', 'An AirTag, SmartTag, Tile or another item tracker', s.sndTracker, (v) => s.sndTracker = v, test: Sfx.tracker, enabled: live),
                  _row(Ph.radio, 'Meshtastic node', 'A Meshtastic radio by its Bluetooth', s.sndMesh, (v) => s.sndMesh = v, test: Sfx.mesh, enabled: live),
                  _row(Ph.eye, 'Watched device', 'A watch-list device turns up', s.sndWatch, (v) => s.sndWatch = v, test: Sfx.watch, enabled: live),
                  _row(Ph.drone, 'Drone appears', 'First sighting this session', s.sndDrone, (v) => s.sndDrone = v, test: Sfx.drone, enabled: live),
                  _row(Ph.arrowFatLinesDown, 'Node down', 'A node drops off the mesh', s.sndNodeDown, (v) => s.sndNodeDown = v, test: Sfx.nodeDown, enabled: live),
                  _row(Ph.arrowFatLinesUp, 'Node back', 'A node comes back', s.sndNodeUp, (v) => s.sndNodeUp = v, test: Sfx.nodeUp, enabled: live),
                  _row(Ph.crosshair, 'Proximity beep', 'A click with each find-it pulse', s.proxBeep, (v) => s.proxBeep = v, enabled: live),
                  _row(Ph.crosshairSimple, 'Motion tracker', 'A pulse and a ping from a radar\'s tracker while it is on view', s.sndMotion, (v) => s.sndMotion = v, enabled: live),
                ],
              ),
              SectionHead(
                'Volume',
                trailing: Text('${Sounds.I.vol}', style: T.code.copyWith(color: C.amber)),
              ),
              Padding(
                padding: const EdgeInsets.fromLTRB(16, 0, 16, 6),
                child: Seg<int>(
                  color: C.amber,
                  items: const [(20, '20'), (40, '40'), (60, '60'), (80, '80'), (100, '100')],
                  value: Sounds.I.vol,
                  onChanged: (v) => _set(() => s.volume = v),
                ),
              ),
              Padding(
                padding: const EdgeInsets.fromLTRB(20, 14, 20, 0),
                child: Text(
                  '${_android && s.alarmSound ? 'The tones are the Tab5\'s. With Sound on silent the alert tones play at $theMachine\'s alarm volume, so they sound '
                            'on silent and vibrate too, and through Do Not Disturb unless it blocks alarms; a node down or back stays a notification sound. ' : 'The tones are the Tab5\'s, played as notification sounds, so they follow $theMachine\'s notification volume and Do Not Disturb. '}'
                  'This volume scales them within it. A signature hit sounds when the device is first heard, and again when it shows up after a '
                  'minute unheard; a tracker and a Meshtastic node have tones of their own, and each switch silences its own: '
                  'with Tracker off a tracker makes no sound. A node down or back sounds once per 30 s at most, and only plays a jingle. '
                  'A lost node being seen always sounds while sounds are on. The proximity beep is the system click, heard only with touch sounds on. '
                  'The motion tracker\'s pulse and pings play through the speaker at this volume, only while the Grove radar\'s tracker is on view, '
                  'and never over TALK.',
                  style: T.meta.copyWith(height: 1.45),
                ),
              ),
            ],
          );
        },
      ),
    );
  }

  Widget _note(IconData i, Color c, String text, {Widget? action}) => Panel(
    edge: c,
    margin: const EdgeInsets.fromLTRB(16, 8, 16, 4),
    padding: const EdgeInsets.all(14),
    child: Row(
      children: [
        Icon(i, size: 18, color: c),
        const SizedBox(width: 10),
        Expanded(
          child: Text(text, style: T.meta.copyWith(color: C.soft, height: 1.4)),
        ),
        if (action != null) ...[const SizedBox(width: 10), action],
      ],
    ),
  );

  /// A switch's row; [off]: one this machine cannot have, greyed out and untappable. Its words
  /// wrap, never cut short.
  Widget _row(IconData i, String t, String sub, bool v, void Function(bool) f, {Sfx? test, bool enabled = true, bool master = false, bool off = false}) {
    final on = v && (enabled || master) && !off;
    return Padding(
      padding: const EdgeInsets.fromLTRB(16, 6, 6, 6),
      child: Row(
        children: [
          IconTile(i, off ? C.off : (on ? (master ? C.green : C.accent) : C.muted)),
          const SizedBox(width: 12),
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text(t, style: T.item.copyWith(color: off ? C.off : (enabled || master ? C.title : C.faint))),
                const SizedBox(height: 2),
                Text(sub, style: T.meta),
              ],
            ),
          ),
          if (test != null)
            TextButton(
              onPressed: App.I.m.muteAll ? null : () => Sounds.I.test(test),
              style: TextButton.styleFrom(minimumSize: const Size(48, 36), padding: const EdgeInsets.symmetric(horizontal: 8)),
              child: Text(
                'TEST',
                style: T.silk.copyWith(color: App.I.m.muteAll ? C.faint : C.accent, fontWeight: FontWeight.w600),
              ),
            ),
          Switch(value: v && !off, onChanged: off ? null : (x) => _set(() => f(x))),
        ],
      ),
    );
  }
}
