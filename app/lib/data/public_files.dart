// Files the user can reach in a file manager, without a storage permission: on Android
// the Downloads folder through MediaStore (Download/OUI-SPY Recon/<sub>, Android 10 and up;
// older ones the app's own folder on shared storage), on a desktop the user's Downloads
// folder (OUI-SPY Recon/<sub>), on an iPhone the app's own documents (<sub>), which the Files
// app shows under On My iPhone, OUI-SPY Recon (Info.plist UIFileSharingEnabled: an iPhone's
// Downloads folder for an app is inside the app, where nothing else reaches it). The wardrive
// backups go here.
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';
import 'package:path_provider/path_provider.dart';

/// The app's own folder, for what it keeps and makes (Talk's messages, FPV snapshots, the probes
/// database, an export before it is saved or shared): the documents folder, where it always was,
/// except on an iPhone, whose documents folder the Files app shows ([PublicFiles.save] puts what
/// is saved there): there the app's support folder, which nothing shows.
Future<Directory> appOwnDir() => defaultTargetPlatform == TargetPlatform.iOS ? getApplicationSupportDirectory() : getApplicationDocumentsDirectory();

class PublicFiles {
  static const _ch = MethodChannel('ouispy/files');

  static bool get _iphone => defaultTargetPlatform == TargetPlatform.iOS;

  /// Where [save] puts what goes under [sub], in the words a toast uses.
  static String placeOf(String sub) => _iphone ? 'Files (On My iPhone, OUI-SPY Recon, $sub)' : 'Downloads (OUI-SPY Recon/$sub)';

  /// The place itself, short: Downloads, or an iPhone's Files app.
  static String get placeName => _iphone ? 'Files' : 'Downloads';

  /// Copies [src] there as [name] (a file of that name already there: Android keeps both,
  /// numbered; a desktop and an iPhone replace it). Returns where it went, or null when it could not.
  static Future<String?> save(String src, {required String name, String sub = '', String mime = 'application/octet-stream'}) async {
    if (Platform.isAndroid) {
      try {
        return await _ch.invokeMethod<String>('saveDownload', {'path': src, 'name': name, 'sub': sub, 'mime': mime});
      } catch (_) {
        return null;
      }
    }
    try {
      final Directory d;
      if (_iphone) {
        d = Directory('${(await getApplicationDocumentsDirectory()).path}${sub.isEmpty ? '' : '/$sub'}');
      } else {
        Directory? dir;
        try {
          dir = await getDownloadsDirectory();
        } catch (_) {}
        dir ??= await getApplicationDocumentsDirectory();
        d = Directory('${dir.path}/OUI-SPY Recon${sub.isEmpty ? '' : '/$sub'}');
      }
      await d.create(recursive: true);
      return (await File(src).copy('${d.path}/$name')).path;
    } catch (_) {
      return null;
    }
  }
}
