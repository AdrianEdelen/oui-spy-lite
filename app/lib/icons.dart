// Icons for labels: the label/value rows (KV), the section heads and the segmented tabs
// pick theirs from here by their text, so every screen gets them without each call site
// naming one. Unknown labels go without (an icon that says nothing is worse than none).
import 'package:flutter/widgets.dart';

import 'theme.dart';

IconData? iconFor(String label) => _icons[label.trim().toLowerCase()];

/// The modules wear the Recon's own creature art: the Feed the groundhog, Detect the
/// spider, Wardrive the squirrel, Hunt the raccoon, Sensors the owl, PCAP the jar, SDR the two
/// yagis crossed and FREEDRIVER the car, as their tiles on the Recon (assets/art, white
/// silhouettes, tinted where they are drawn). Null: an icon above.
String? artFor(String label) => _art[label.trim().toLowerCase()];

const _art = <String, String>{
  'feed': 'assets/art/marker-marmot.png',
  'detect': 'assets/art/marker-spider.png',
  'wardrive': 'assets/art/marker-squirrel.png',
  'current wardrive': 'assets/art/marker-squirrel.png',
  'hunt': 'assets/art/marker-raccoon.png',
  'foxhunt': 'assets/art/marker-raccoon.png',
  'foxhunter': 'assets/art/marker-raccoon.png',
  'find it': 'assets/art/marker-raccoon.png',
  'hunt setup': 'assets/art/marker-raccoon.png',
  'sensors': 'assets/art/marker-owl.png',
  'pcap': 'assets/art/marker-jar.png',
  'sdr': 'assets/art/yagis.png', // firmware/.../recon_shell/art/make_icons.py app_mark
  'rx': 'assets/art/yagis.png', // the SDR's RX (sdr_module.dart): its yagis
  'freedriver': _car, // the car the map has (marker-car.png), as its tile: make_icons.py app_mark
  'games': 'assets/art/gamepad.png', // GAMES' tile on the Recon: make_icons.py gamepad_art
};

const _car = 'assets/art/car.png';

/// How many times as wide as a square picture [art] is drawn: the car is low and wide, so in a
/// square it would read much smaller than the rest. Its height stays within an icon's.
double artWide(String art) => art == _car ? 1.6 : 1;

/// A label's mark at [size] in [color]: its creature (a touch larger, the silhouettes being
/// finer than a glyph) or its icon; [icon] given wins over both. Null when it has none.
Widget? labelMark(String label, double size, Color color, {IconData? icon}) {
  if (icon == null) {
    if (artFor(label) case final a?) {
      return Tinted(a, width: (size + 2) * artWide(a), height: size + 2, color: color);
    }
  }
  final i = icon ?? iconFor(label);
  return i == null ? null : Icon(i, size: size, color: color);
}

/// The app's own icons, for what Phosphor has none of (assets/fonts/OuiIcons.ttf, drawn
/// like Phosphor regular by tool/make_icon_font.py).
class OuiIcons {
  static const fox = IconData(0xE000, fontFamily: 'OuiIcons');
}

const _icons = <String, IconData>{
  // identity
  'mac': Ph.fingerprint, 'address': Ph.fingerprint, 'our address': Ph.fingerprint, 'fingerprint': Ph.fingerprint,
  'node': Ph.graph, 'node id': Ph.identificationBadge, 'id type': Ph.identificationBadge, 'kind': Ph.tag,
  'maker': Ph.factory, 'maker code': Ph.factory, 'maker prefixes': Ph.factory, 'radio maker': Ph.factory, 'company': Ph.buildings, 'vendor tags': Ph.tag,
  'who made it': Ph.factory, 'makers': Ph.factory, 'chip': Ph.cpu, 'model': Ph.cube, 'appearance': Ph.shapes,
  'description': Ph.textAlignLeft, 'detail': Ph.info, 'notes': Ph.notePencil, 'callsign': Ph.identificationCard,
  'operator': Ph.user, 'aircraft': Ph.airplaneTilt, 'drone': Ph.drone, 'drones': Ph.drone, 'faa record': Ph.certificate,
  'remote id': Ph.broadcast, 'match': Ph.crosshair, 'supporting': Ph.sealCheck, 'services': Ph.squaresFour,
  // radio
  'signal': Ph.cellSignalHigh, 'best signal': Ph.cellSignalFull, 'channel': Ph.waveform, 'mesh channel': Ph.waveform,
  'channels': Ph.waveform, 'by channel': Ph.waveform, 'channel map': Ph.waveform, 'radio': Ph.radio, 'tx power': Ph.lightning,
  'security': Ph.lockKey, 'hidden / wps': Ph.eyeSlash, 'standard': Ph.wifiHigh, 'top legacy rate': Ph.gauge,
  'country': Ph.globe, 'adverts': Ph.megaphone, 'frames': Ph.stack, 'scan': Ph.magnifyingGlass, 'dwell': Ph.timer,
  'hop mask': Ph.shuffle, 'heard by': Ph.ear, 'heard on the radio': Ph.ear, 'closest node': Ph.mapPinLine,
  'best neighbour': Ph.users, 'mesh neighbours': Ph.users, 'who hears whom': Ph.graph, 'peers': Ph.users,
  'link to home': Ph.linkSimple, 'mesh': Ph.graph, 'esp-now mesh': Ph.graph, 'transmitters': Ph.broadcast, '5.8 ghz fpv': Ph.videoCamera,
  // place and motion
  'position': Ph.mapPin, 'placed at': Ph.mapPin, 'altitude': Ph.mountains, 'height': Ph.arrowsVertical,
  'speed': Ph.gauge, 'heading': Ph.compass, 'where it was heard': Ph.mapTrifold, 'map': Ph.mapTrifold,
  'map layer': Ph.stack, 'layer': Ph.stack, 'triangulation': Ph.crosshairSimple, 'range circles for': Ph.circleDashed,
  // time
  'first seen': Ph.clockCounterClockwise, 'first heard': Ph.clockCounterClockwise, 'last seen': Ph.clock,
  'last heard': Ph.clock, 'last sent': Ph.paperPlaneTilt, 'uptime': Ph.timer, 'up': Ph.timer, 'when': Ph.calendar,
  'session': Ph.calendarBlank, 'last restart': Ph.arrowClockwise, 'over time': Ph.chartLine,
  'discovered over time': Ph.chartLine, 'last two minutes': Ph.clock, 'past flights': Ph.clockCounterClockwise,
  'past wardrives': Ph.clockCounterClockwise,
  // counts
  'sightings': Ph.eye, 'reports': Ph.listBullets, 'node reports': Ph.listBullets, 'home reports': Ph.listBullets,
  'messages': Ph.chatText, 'sent': Ph.paperPlaneTilt, 'sent / heard': Ph.arrowsDownUp, 'read': Ph.envelopeOpen,
  // the board and its firmware
  'firmware': Ph.cpu, 'update firmware': Ph.arrowCircleUp, 'version': Ph.tag, 'mode version': Ph.tag, 'build': Ph.hammer,
  'build kind': Ph.hammer, 'mode': Ph.sliders, 'switch mode': Ph.sliders, 'status': Ph.pulse, 'read status': Ph.pulse,
  'free heap': Ph.memory, 'signatures': Ph.fingerprint, 'presets': Ph.stack, 'same as which node?': Ph.copy,
  'list crc': Ph.hash, 'sha-256': Ph.hash, 'size': Ph.ruler,
  'file': Ph.file, 'image': Ph.fileArchive, 'key': Ph.key, 'fleet key': Ph.key, 'other key': Ph.key,
  'live': Ph.broadcast, 'previous': Ph.arrowUUpLeft, 'source': Ph.plug, 'home': Ph.house, 'saved tiles': Ph.hardDrives,
  'last error': Ph.warning, 'identity': Ph.identificationBadge, 'identify': Ph.lightbulb, 'reboot': Ph.arrowClockwise,
  'reboot all remotes': Ph.arrowClockwise, 'wipe': Ph.eraser, 'wipe every node': Ph.eraser, 'commands': Ph.terminal,
  'dashboard commands': Ph.terminal, 'console': Ph.terminalWindow, 'calibration': Ph.target,
  'calibrated devices': Ph.target, 'model and calibrations': Ph.target, 'node offsets': Ph.sliders,
  // connections and services
  'server': Ph.hardDrives, 'broker': Ph.shareNetwork, 'topic': Ph.hash, 'connections': Ph.plugs,
  'connectors': Ph.plugs, 'connectors and data': Ph.plugs, 'dashboard connectors': Ph.plugs, 'atak': Ph.shareNetwork,
  'share with atak': Ph.shareNetwork, 'meshtastic': Ph.broadcast, 'usb on the dashboard': Ph.usb,
  'ports on the dashboard': Ph.usb, 'on the dashboard': Ph.hardDrives, 'on the node': Ph.cpu, 'github token': Ph.githubLogo,
  'releases repo': Ph.githubLogo, 'installed': Ph.checkCircle, 'loaded': Ph.checkCircle,
  // screens and sections
  'nodes': Ph.graph, 'fleet': Ph.graph, 'remotes': Ph.graph, 'devices': Ph.devices, 'device': Ph.deviceMobile,
  'detections': Ph.binoculars, 'detector': Ph.binoculars, 'alerts': Ph.bellRinging, 'alerts on this phone': Ph.bellRinging,
  'on a detection': Ph.bellRinging, 'sound': Ph.speakerHigh, 'beep per tier': Ph.speakerHigh,
  'beep three times': Ph.speakerHigh, 'muted devices': Ph.speakerSlash, 'events': Ph.lightning, 'inbox': Ph.tray,
  'networks': Ph.wifiHigh, 'wardrivers': Ph.car, 'wardrive': Ph.car, 'export': Ph.export, 'detections csv': Ph.fileCsv,
  'detections json': Ph.fileCode, 'pcap': Ph.fileArchive, 'data': Ph.database, 'settings': Ph.gearSix, 'app': Ph.appWindow, 'theme': Ph.palette,
  'actions': Ph.lightning, 'group': Ph.users, 'clear': Ph.broom, 'clear all detections': Ph.broom,
  'clear detection history': Ph.broom, 'clear saved tiles': Ph.broom, 'forget': Ph.trash, 'by node': Ph.graph,
  'by type': Ph.tag, 'by vendor': Ph.factory, 'in the air now': Ph.drone, 'heard in this window': Ph.ear,
  'turns up with': Ph.usersThree, 'over the air': Ph.broadcast, 'metrics': Ph.chartBar, 'mesh status': Ph.graph,
  'fleet control': Ph.sliders, 'sky spy': Ph.drone, 'foxhunter': OuiIcons.fox, 'find it': OuiIcons.fox, 'hunt': OuiIcons.fox, 'foxhunt': OuiIcons.fox,
  'hunt setup': OuiIcons.fox,
  'ble sniff': Ph.bluetooth, 'flock-you': Ph.camera, 'board': Ph.cpu, 'earlier': Ph.clockCounterClockwise,
  'home assistant': Ph.houseLine, 'what goes': Ph.listChecks, 'positions': Ph.mapPin, 'in home assistant': Ph.houseLine,
  'home assistant broker': Ph.shareNetwork, 'what goes to home assistant': Ph.listChecks, 'positions to home assistant': Ph.mapPin,
  'where it goes': Ph.arrowSquareOut, 'mqtt': Ph.wifiHigh, 'tak server': Ph.mapPin, 'reticulum': Ph.chatsCircle, 'dashboard data': Ph.database,
  'mcp': Ph.sparkle, 'on the recon': Ph.cpu, 'model provider': Ph.plugsConnected, 'grants': Ph.lockKey, 'about': Ph.info, 'about and credits': Ph.info,
  'ask': Ph.chatCircleText, 'intel': Ph.detective,
  'siggen': Ph.waveSine, 'signal generator': Ph.waveSine, 'tx': Ph.waveSine, // the SDR's TX: SIGGEN
  'feed': Ph.rss, 'detect': Ph.binoculars, 'sdr': Ph.waveform, 'sensors': Ph.thermometer, 'sensor': Ph.thermometer, 'current wardrive': Ph.car, 'everything': Ph.globe,
};
