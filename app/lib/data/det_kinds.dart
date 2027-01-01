// What a detection is beyond its radio: an item tracker or a Meshtastic node, read from the
// signature that caught it (its filter type and what matched, as the board reports them), never
// from its description, which anyone can write. The same rules as the Recon's own lists
// (firmware lib/oui_mesh/src/det_kind.c), and the same sources (the Recon's trackers and
// meshtastic presets, firmware lib/blue_modes/src/det_presets.h):
//   Apple Find My away from its owner   company data 004C:1219<status>, status & 0x30 the device
//                                       (1 AirTag, 2 another maker's accessory, 3 AirPods; 0 an
//                                       iPhone, iPad or Mac, which is no tracker)
//   Samsung SmartTag                    service UUID FD5A (set up), FD59 (not yet); FD69 is a
//                                       Galaxy phone in lost mode, no tracker
//   Tile                                FEED (activated), FEEC (not yet)
//   Chipolo, Pebblebee (own networks)   FE33, FA25
//   any make, the DULT standard         FCB2
//   Google Find Hub tag                 "FEAA:40" / "FEAA:41", the Recon's own frame check (a
//                                       plain FEAA is any Eddystone beacon)
//   Meshtastic node                     the 128-bit service UUID 6ba1b218-15a8-461f-9fa8-
//                                       5dcae273eafd, as much as the mesh carries (17 characters)
//
// A mesh sensor's detection is its own type, SENSE (firmware lib/oui_mesh/src/sense_core.h
// SENSE_DTYPE), what matched naming the sensor: "radar", someone a mesh radar sees (a person).
import 'alert_catalog_gen.dart';
import 'exp_flags.dart';
import 'model.dart';

enum DetKind { flock, police, glasses, tracker, drone, meshtastic, person, sensor }

/// A detection's kind and what it is in a few words ("AirTag", "Flock camera", "Axon body cam").
class KindOf {
  const KindOf(this.kind, this.what);
  final DetKind kind;
  final String what;
  bool get flock => kind == DetKind.flock;
  bool get police => kind == DetKind.police;
  bool get glasses => kind == DetKind.glasses;
  bool get tracker => kind == DetKind.tracker;
  bool get drone => kind == DetKind.drone;
  bool get meshtastic => kind == DetKind.meshtastic;

  /// Someone a mesh sensor saw (a radar's person), or another sensor's event.
  bool get sensed => kind == DetKind.person || kind == DetKind.sensor;
}

/// A detection a mesh sensor made (type SENSE): no radio of its own, placed by its sensor.
bool isSensed(String type) => type.toUpperCase() == 'SENSE';

const _svc = <String, String>{
  'FD5A': 'Samsung SmartTag',
  'FD59': 'Samsung SmartTag, not set up',
  'FEED': 'Tile',
  'FEEC': 'Tile, not activated',
  'FE33': 'Chipolo',
  'FA25': 'Pebblebee',
  'FCB2': 'tracker (DULT standard)',
};

const _meshtastic = '6BA1B21815A8461F9FA85DCAE273EAFD';
const _base = '00001000800000805F9B34FB';

String _hex(String s) => s.toUpperCase().replaceFirst(RegExp(r'^0X'), '');

const _flockTerms = [
  'flock',
  'penguin',
  'raven',
  'fs ext battery',
  'fs-',
  'alpr',
  'plate reader',
  'genetec',
];

const _policeTerms = [
  'axon',
  'taser',
  '00:25:df',
  '0025df',
  '034d',
  'fc81',
  'fe6b',
  'fe6c',
  'i-pro',
  'ipro',
  'd4:2d:c5',
  'd42dc5',
  'motorola',
  'watchguard',
  'digital ally',
  'bodyworn',
  'body cam',
  'shotspotter',
  'police',
  'bwc',
];

const _glassesTerms = [
  'meta',
  'ray-ban',
  'rayban',
  'wayfarer',
  'oakley',
  '0d53',
  'fd5f',
  'snap',
  'spectacles',
  '03c2',
  'fe45',
  'vuzix',
  'gopro',
  'insta360',
  'plaud',
  'wearable',
  'glasses',
];

const _droneTerms = [
  'drone',
  'remote id',
  'dji',
  'skydio',
  'parrot',
  'teal drone',
  'fffa',
  '08aa',
];

String _stripSepLower(String s) => s.toLowerCase().replaceAll(':', '').replaceAll('-', '');

String _stripPresetPrefix(String descr) {
  final lower = descr.toLowerCase();
  for (final c in alertCategories) {
    for (final p in c.presetPrefixes) {
      if (lower.startsWith(p.toLowerCase())) {
        return descr.substring(p.length).trimLeft();
      }
    }
  }
  return descr;
}

String? _classifyCategoryId({
  required String type,
  required String match,
  String descr = '',
  String name = '',
  String mac = '',
}) {
  final mLower = match.toLowerCase();
  final mNorm = _stripSepLower(match);
  final macNorm = _stripSepLower(mac);
  final bodyLower = _stripPresetPrefix(descr).toLowerCase();
  final nameLower = name.toLowerCase();
  final descrLower = descr.toLowerCase();

  // Pass 1: exact matches, tokens (raw & colon/dash-stripped), and device terms on prefix-stripped description.
  for (final c in alertCategoriesByClassifyOrder) {
    for (final ex in c.exactMatches) {
      if (mLower == ex) return c.id;
    }
    for (final tok in c.matchTokens) {
      if (mLower.contains(tok) || mNorm.contains(tok) || macNorm.contains(tok)) return c.id;
    }
    for (final term in c.matchTerms) {
      if (bodyLower.contains(term) || mLower.contains(term) || nameLower.contains(term)) return c.id;
    }
  }

  // Pass 2: preset prefix fallback so new signatures added to a preset inherit its category automatically.
  for (final c in alertCategoriesByClassifyOrder) {
    for (final p in c.presetPrefixes) {
      if (descrLower.startsWith(p.toLowerCase())) return c.id;
    }
  }
  return null;
}

/// Classify a detection from structured signature match and text metadata.
KindOf? classifyDetection({
  required String type,
  required String match,
  String descr = '',
  String name = '',
  String mac = '',
}) {
  final exact = kindOf(type, match);
  if (exact != null) return exact;
  final t = type.toUpperCase();
  if (t == 'RID') return const KindOf(DetKind.drone, 'Drone (Remote ID)');
  final hay = '$type $match $descr $name $mac'.toLowerCase();

  if (ExpFlags.customAlertTones) {
    final catId = _classifyCategoryId(type: type, match: match, descr: descr, name: name, mac: mac);
    switch (catId) {
      case 'flock':
        final what = hay.contains('penguin')
            ? 'Flock Penguin battery'
            : hay.contains('raven')
            ? 'Raven acoustic sensor'
            : hay.contains('genetec')
            ? 'Genetec plate reader'
            : 'Flock / ALPR camera';
        return KindOf(DetKind.flock, what);
      case 'police':
        final what = hay.contains('axon') || hay.contains('taser')
            ? 'Axon / TASER'
            : hay.contains('i-pro') || hay.contains('ipro')
            ? 'i-PRO body cam'
            : hay.contains('motorola')
            ? 'Motorola Solutions'
            : hay.contains('watchguard')
            ? 'WatchGuard camera'
            : hay.contains('digital ally')
            ? 'Digital Ally camera'
            : hay.contains('shotspotter')
            ? 'ShotSpotter sensor'
            : 'Police / body cam';
        return KindOf(DetKind.police, what);
      case 'glasses':
        final what = hay.contains('ray-ban') || hay.contains('rayban') || hay.contains('wayfarer') || hay.contains('meta') || hay.contains('oakley')
            ? 'Meta / Ray-Ban glasses'
            : hay.contains('snap') || hay.contains('spectacles')
            ? 'Snap Spectacles'
            : hay.contains('gopro')
            ? 'GoPro camera'
            : hay.contains('insta360')
            ? 'Insta360 camera'
            : hay.contains('plaud')
            ? 'PLAUD recorder'
            : 'Smart glasses / wearable';
        return KindOf(DetKind.glasses, what);
      case 'tracker':
        return const KindOf(DetKind.tracker, 'Tracker');
      case 'drone':
        return const KindOf(DetKind.drone, 'Drone');
      case 'hit':
        return null;
    }
    if (descr.toUpperCase().startsWith('DRONE')) {
      return const KindOf(DetKind.drone, 'Drone');
    }
    return null;
  }

  if (_flockTerms.any(hay.contains)) {
    final what = hay.contains('penguin')
        ? 'Flock Penguin battery'
        : hay.contains('raven')
        ? 'Raven acoustic sensor'
        : hay.contains('genetec')
        ? 'Genetec plate reader'
        : 'Flock / ALPR camera';
    return KindOf(DetKind.flock, what);
  }
  if (_policeTerms.any(hay.contains)) {
    final what = hay.contains('axon') || hay.contains('taser')
        ? 'Axon / TASER'
        : hay.contains('i-pro') || hay.contains('ipro')
        ? 'i-PRO body cam'
        : hay.contains('motorola')
        ? 'Motorola Solutions'
        : hay.contains('watchguard')
        ? 'WatchGuard camera'
        : hay.contains('digital ally')
        ? 'Digital Ally camera'
        : hay.contains('shotspotter')
        ? 'ShotSpotter sensor'
        : 'Police / body cam';
    return KindOf(DetKind.police, what);
  }
  if (_glassesTerms.any(hay.contains)) {
    final what = hay.contains('ray-ban') || hay.contains('rayban') || hay.contains('wayfarer') || hay.contains('meta') || hay.contains('oakley')
        ? 'Meta / Ray-Ban glasses'
        : hay.contains('snap') || hay.contains('spectacles')
        ? 'Snap Spectacles'
        : hay.contains('gopro')
        ? 'GoPro camera'
        : hay.contains('insta360')
        ? 'Insta360 camera'
        : hay.contains('plaud')
        ? 'PLAUD recorder'
        : 'Smart glasses / wearable';
    return KindOf(DetKind.glasses, what);
  }
  if (_droneTerms.any(hay.contains) || descr.toUpperCase().startsWith('DRONE')) {
    return const KindOf(DetKind.drone, 'Drone');
  }
  return null;
}

/// [type] as the board prints it (SVC, MFR, UUID...), [match] what matched.
KindOf? kindOf(String type, String match) {
  final t = type.toUpperCase();
  if (t == 'SENSE') {
    final k = match.trim().toLowerCase();
    return k == 'radar' ? const KindOf(DetKind.person, 'Presence detected') : KindOf(DetKind.sensor, k.isEmpty ? 'Sensor' : '${k[0].toUpperCase()}${k.substring(1)} sensor');
  }
  if (t == 'RID') return const KindOf(DetKind.drone, 'Drone (Remote ID)');
  final m = _hex(match.trim());
  switch (t) {
    case 'SVC':
      if (m == 'FEAA:40') return const KindOf(DetKind.tracker, 'Google Find Hub tag');
      if (m == 'FEAA:41') return const KindOf(DetKind.tracker, 'Google Find Hub tag, separated');
      final w = _svc[m];
      return w == null ? null : KindOf(DetKind.tracker, w);
    case 'MFR':
      final f = RegExp(r'^004C:1219([0-9A-F]{2})').firstMatch(m);
      if (f == null) return null;
      final st = int.parse(f[1]!, radix: 16);
      if (st == 0) return null; // an iPhone, iPad or Mac away from its owner
      return KindOf(DetKind.tracker, switch ((st & 0x30) >> 4) {
        1 => 'AirTag',
        2 => 'Find My accessory',
        3 => 'AirPods',
        _ => 'Find My tag',
      });
    case 'UUID':
      final u = m.replaceAll('-', '');
      if (u.length >= 15 && u.length <= 32 && _meshtastic.startsWith(u)) return const KindOf(DetKind.meshtastic, 'Meshtastic node');
      // a tracker's 16-bit UUID on the Bluetooth base UUID
      if (u.length == 32 && u.startsWith('0000') && u.substring(8) == _base) {
        final w = _svc[u.substring(4, 8)];
        if (w != null) return KindOf(DetKind.tracker, w);
      }
      return null;
  }
  return null;
}

/// [d]'s kind, or null for any other detection.
KindOf? detKind(Det d) => classifyDetection(
  type: d.type,
  match: d.match,
  descr: d.descr,
  name: d.name,
  mac: d.mac,
);
