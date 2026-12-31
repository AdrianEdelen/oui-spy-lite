// A file the app made (an export, a capture, a WiGLE CSV, a log) handed on: the share sheet on a
// phone, the share menu on the Mac. Linux has none (share_plus shares no files there: it threw,
// and every export failed): the file is saved to Downloads/OUI-SPY Recon/<sub>, the folder opens
// in the file manager, and a toast says where it went.
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:flutter/widgets.dart';
import 'package:share_plus/share_plus.dart';

import '../main.dart' show App;
import 'public_files.dart';

/// Hands [path] on ([subject]: what a mail or a chat names it). On Linux saved to Downloads
/// (under [sub]) instead. Throws when neither worked.
Future<void> shareFile(String path, {String? subject, String sub = 'Exports'}) async {
  final name = path.split('/').last;
  if (defaultTargetPlatform == TargetPlatform.linux) {
    final to = await PublicFiles.save(path, name: name, sub: sub);
    if (to == null) throw StateError('could not save $name to Downloads');
    final home = Platform.environment['HOME'] ?? '';
    App.I.m.toast('saved to ${home.isNotEmpty && to.startsWith(home) ? '~${to.substring(home.length)}' : to}');
    try {
      await Process.start('xdg-open', [File(to).parent.path], mode: ProcessStartMode.detached);
    } catch (_) {} // no file manager to open: the toast says where it is
    return;
  }
  await SharePlus.instance.share(ShareParams(files: [XFile(path)], subject: subject ?? name, sharePositionOrigin: shareAnchor()));
}

/// Where an iPad's share sheet points from (an iPad refuses one without it: the share threw):
/// the middle of the screen. Null elsewhere (a phone's sheet comes up from the bottom).
Rect? shareAnchor() {
  if (defaultTargetPlatform != TargetPlatform.iOS) return null;
  final v = WidgetsBinding.instance.platformDispatcher.views.firstOrNull;
  if (v == null || v.devicePixelRatio <= 0) return null;
  final s = v.physicalSize / v.devicePixelRatio;
  return Rect.fromCenter(center: Offset(s.width / 2, s.height / 2), width: 1, height: 1);
}
