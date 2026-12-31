// The logins (the dashboard's access token, the WiGLE API token) in the Keystore-wrapped store,
// out of the preferences Android's backups carry (lib/data/secrets.dart): one an earlier version
// kept there moves over the first time it is read and leaves them; a store that fails loses no
// login.
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/secrets.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:shared_preferences/shared_preferences.dart';

/// A store that fails at every call.
class _Broken extends Fake implements FlutterSecureStorage {}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  test("a login kept in the plain preferences moves into the Keystore's store and leaves them; changed or cleared, only there", () async {
    SharedPreferences.setMockInitialValues({'token': 'dash-secret', 'wigle_api_name': 'AIDabc', 'wigle_api_token': 'wigle-secret'});
    FlutterSecureStorage.setMockInitialValues({});
    final p = await SharedPreferences.getInstance();

    final s = Settings();
    await s.load();
    expect(s.token, 'dash-secret');
    expect(p.getString('token'), isNull, reason: 'out of the preferences the backups carry');
    expect(await Secrets.store.read(key: 'dash_token'), 'dash-secret');

    // the WiGLE token likewise; the API name, shown in the app, stays a setting
    final w = Wardrive(persist: false);
    expect(await w.hasWigle(), isTrue);
    expect(await w.wigleName(), 'AIDabc');
    expect(p.getString('wigle_api_token'), isNull);
    expect(p.getString('wigle_api_name'), 'AIDabc');
    expect(await Secrets.store.read(key: 'wigle_api_token'), 'wigle-secret');

    // read again: from the store, still nothing in the preferences
    final s2 = Settings();
    await s2.load();
    expect(s2.token, 'dash-secret');

    // changed, and cleared: in the store only
    s.token = 'new-dash';
    await s.save();
    expect(p.getString('token'), isNull);
    expect(await Secrets.store.read(key: 'dash_token'), 'new-dash');
    await w.setWigle('AIDabc', 'other-secret');
    expect(p.getString('wigle_api_token'), isNull);
    expect(await Secrets.store.read(key: 'wigle_api_token'), 'other-secret');
    await w.setWigle('', '');
    expect(await Secrets.store.read(key: 'wigle_api_token'), isNull);
    expect(p.getString('wigle_api_name'), isNull);
    expect(await w.hasWigle(), isFalse);
  });

  test('a store that fails loses no login: the old place still answers, and keeps it', () async {
    SharedPreferences.setMockInitialValues({'token': 'dash-secret'});
    final was = Secrets.store;
    Secrets.store = _Broken();
    addTearDown(() => Secrets.store = was);
    final p = await SharedPreferences.getInstance();

    final s = Settings();
    await s.load();
    expect(s.token, 'dash-secret');
    expect(p.getString('token'), 'dash-secret', reason: 'not taken away: the store never had it');
    s.token = 'changed';
    await s.save();
    expect(p.getString('token'), 'changed');
  });
}
