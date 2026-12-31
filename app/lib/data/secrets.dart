// The app's logins: the WiGLE API token and the dashboard's access token (the MCP providers'
// keys keep their own, mcp_settings.dart). They live in the Keystore-wrapped store
// (flutter_secure_storage), which never leaves this phone: Android's backups and a move to a
// new phone leave it out (res/xml/backup_rules.xml, data_extraction_rules.xml), and its key
// is in the Keystore, so a copied file could not be read anyway. Until 2026-11-25 these two sat
// in the plain preferences, which the backups carry; one kept there moves here the first time
// it is read, and leaves them.
//
// On Linux the store is the desktop's keyring (the Secret Service, which GNOME Keyring and
// KWallet run, through libsecret). A desktop may run none, keep it locked, or have no default
// collection in it: then every login (these, the MCP keys, Home Assistant's) lasts until the app
// quits, [problem] says why where logins are typed (views/secrets_note.dart), and none goes to
// the plain preferences instead. A locked one (a desktop signed in to automatically) asks for its
// password when the app first reads a login; cancelled, it is not asked again that run
// ([declined]). Every login goes in and out through [get] and [put].
import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart' show PlatformException;
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:shared_preferences/shared_preferences.dart';

class Secrets {
  /// The store (a test sets its own), as McpSettings keeps its keys.
  static FlutterSecureStorage store = const FlutterSecureStorage(mOptions: MacOsOptions(usesDataProtectionKeychain: false));

  /// Why logins do not keep on this computer, in the user's words; null while the store works
  /// (and on a phone or a Mac, whose store does). Set by any login's failed read or write (these,
  /// McpSettings', HomeAssistant's), cleared by one that worked.
  static final problem = ValueNotifier<String?>(null);

  /// The store answered: it works (a keyring started since, or unlocked). Logins a locked
  /// keyring kept from this run are still unread: they come back when the app opens again.
  static void worked() {
    final now = _unread.isEmpty
        ? null
        : 'The keyring is open now: any other login kept in it comes back the next time the app opens.';
    if (problem.value != now) problem.value = now;
  }

  /// A call to the store failed with [e]: why, said under every login (Linux).
  static void failed(Object e) {
    final why = whyNot(e);
    if (why != null && why != problem.value) problem.value = why;
  }

  /// The store's failure [e] in the user's words: Linux's keyring (libsecret's errors, as
  /// flutter_secure_storage_linux hands them on). Null elsewhere.
  @visibleForTesting
  static String? whyNot(Object e) {
    if (defaultTargetPlatform != TargetPlatform.linux) return null;
    final code = e is PlatformException ? e.code : '';
    final said = e is PlatformException ? '${e.message}' : '$e';
    if (code == 'KeyringLocked') {
      return 'The keyring stayed locked, so the logins kept in it are not read this time, and one typed here lasts only until the app quits. Open the app again and unlock the keyring when the desktop asks (its password is usually the one you sign in with).';
    }
    // the Secret Service runs, but its default alias names no collection (no Login keyring
    // made at sign-in, and nothing to ask for one)
    if (said.contains('/collection/') || said.contains('/aliases/')) {
      return 'The keyring has no default collection to keep logins in, so a login typed here lasts only until the app quits. Make one (Passwords and Keys calls it Login), then save the login once more.';
    }
    return 'No keyring on this computer (the Secret Service that GNOME Keyring or KWallet runs), so a login typed here lasts only until the app quits. With one running and unlocked, save the login once more.';
  }

  /// A login the store would not take stays in the plain preferences rather than be lost: a
  /// phone's or a Mac's store fails only for a restored backup. Not on Linux, where it fails for
  /// want of a keyring, and the preferences file would hold the login readable on the disk.
  static bool get plainFallback => defaultTargetPlatform != TargetPlatform.linux;

  /// Linux: the keyring stayed locked when a login was asked of it (the person cancelled the
  /// desktop's unlock prompt): no read asks it again this run, so the app opens with one prompt,
  /// not one for each login (GNOME asked five times in a row before the window showed,
  /// 2026-11-28). A save still asks, the person having acted; one that works ends it.
  static bool declined = false;

  /// The logins a locked keyring kept from this run (Linux): what [worked] says once it opens.
  static final _unread = <String>{};

  /// Linux: one call to the keyring at a time, so a read that waited behind a prompt sees what
  /// came of it ([declined]) before it asks again. [_busy]: the call under way, null when none
  /// (nothing waited on then).
  static Future<void>? _busy;
  static Future<T> _inTurn<T>(Future<T> Function() f) async {
    if (defaultTargetPlatform != TargetPlatform.linux) return f();
    while (_busy != null) {
      await _busy;
    }
    final done = Completer<void>();
    _busy = done.future;
    try {
      return await f();
    } finally {
      _busy = null;
      done.complete();
    }
  }

  static void _missed(Object e, String key) {
    if (defaultTargetPlatform == TargetPlatform.linux && e is PlatformException && e.code == 'KeyringLocked') {
      declined = true;
      _unread.add(key);
    }
    failed(e);
  }

  /// [key] from [from] (the app's store, or a test's), null when it holds none. Throws as the
  /// store does, the reason said ([problem]); once [declined], at once, with nothing asked.
  static Future<String?> get(FlutterSecureStorage from, String key) => _inTurn(() async {
    final String? v;
    try {
      if (declined) throw PlatformException(code: 'KeyringLocked', message: 'the keyring stayed locked when the app asked earlier');
      v = await from.read(key: key);
    } catch (e) {
      _missed(e, key);
      rethrow;
    }
    _unread.remove(key);
    worked();
    return v;
  });

  /// Keeps [value] as [key] in [from]; '' takes it away. Asks the keyring even once [declined]:
  /// the person is saving. Throws as the store does, the reason said ([problem]).
  static Future<void> put(FlutterSecureStorage from, String key, String value) => _inTurn(() async {
    try {
      if (value.isEmpty) {
        await from.delete(key: key);
      } else {
        await from.write(key: key, value: value);
      }
    } catch (e) {
      _missed(e, key);
      rethrow;
    }
    declined = false;
    _unread.remove(key);
    worked();
  });

  /// Back to how a launch finds it (a test's).
  @visibleForTesting
  static void reset() {
    _busy = null;
    declined = false;
    _unread.clear();
    problem.value = null;
  }

  /// The secret [key] names, moving one an earlier version kept in [prefs] under [old] into the
  /// store first (out of the preferences once the store holds it). Should the store fail, the
  /// old place still answers: a login is never lost.
  static Future<String> read(SharedPreferences prefs, String key, {required String old}) async {
    final was = prefs.getString(old);
    try {
      if (was != null && was.isNotEmpty && !declined) await put(store, key, was);
      final v = await get(store, key) ?? '';
      if (was != null && (was.isEmpty || v == was)) await prefs.remove(old);
      return v;
    } catch (e) {
      return was ?? '';
    }
  }

  /// Keeps [value] as [key] ('' takes it away), and none of it in [prefs] under [old]. Should
  /// the store fail, it stays in the preferences rather than be lost ([plainFallback]; on Linux
  /// it lasts until the app quits, the caller holding it).
  static Future<void> write(SharedPreferences prefs, String key, String value, {required String old}) async {
    try {
      await put(store, key, value);
    } catch (e) {
      if (value.isEmpty || !plainFallback) {
        await prefs.remove(old);
      } else {
        await prefs.setString(old, value);
      }
      return;
    }
    await prefs.remove(old);
  }
}
