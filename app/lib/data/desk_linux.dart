// Linux: the app in the desktop's app list, with its icon, as a phone's app is on its launcher. A
// release is a folder from a tarball with no installer, so at launch (a release build) the app
// writes its own desktop entry under ~/.local/share/applications when there is none or it points
// at another folder (the bundle moved). GNOME on Wayland finds a window's icon through the entry
// named for the app's id (StartupWMClass; the runner sets the id, linux/runner/my_application.cc).
import 'dart:io';

import 'package:flutter/foundation.dart';

class DeskLinux {
  /// The app's id (linux/CMakeLists.txt APPLICATION_ID).
  static const id = 'com.colonelpanic.ouispy.ouispy_mesh';

  /// The entry for the bundle whose executable is [exe] (its icon in data/ beside it).
  @visibleForTesting
  static String entry(String exe) {
    final dir = exe.substring(0, exe.lastIndexOf('/'));
    // the spec's quoting: the path in double quotes, with ", `, $ and \ escaped
    final q = exe.replaceAllMapped(RegExp(r'["`$\\]'), (m) => '\\${m[0]}');
    return [
      '[Desktop Entry]',
      'Type=Application',
      'Name=OUI SPY',
      'GenericName=OUI SPY Recon',
      'Comment=Recon and OUI SPY boards, the maps, drones and the mesh',
      'Exec="$q"',
      'Icon=$dir/data/app_icon.png',
      'Terminal=false',
      'Categories=Network;Utility;',
      'StartupWMClass=$id',
      '',
    ].join('\n');
  }

  /// Writes the entry when it is missing or says something else. Nothing off Linux, or in a
  /// debug or profile build (its bundle is a build folder).
  static Future<void> integrate() async {
    if (!Platform.isLinux || !kReleaseMode) return;
    final home = Platform.environment['HOME'] ?? '';
    if (home.isEmpty) return;
    final data = Platform.environment['XDG_DATA_HOME'] ?? '$home/.local/share';
    final f = File('$data/applications/$id.desktop');
    final body = entry(Platform.resolvedExecutable);
    try {
      if (await f.exists() && await f.readAsString() == body) return;
      await f.parent.create(recursive: true);
      await f.writeAsString(body);
    } catch (_) {} // a read-only home: the app runs all the same
  }
}
