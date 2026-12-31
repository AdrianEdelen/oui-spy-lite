// Following the linked Recon's theme (Settings > Theme, Follow the Recon): the Recon's `OK theme`
// line read off its console; the app wearing what it says while it follows, kept for the next
// launch; a theme the app does not have, or the switch off, changing nothing; a pick in the app
// sent to the Recon only while the app follows; nothing sent with no Recon linked; the switch kept
// across a restart.
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/theme_picker.dart';
import 'package:shared_preferences/shared_preferences.dart';

Future<Settings> _settings() async {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final s = Settings();
  await s.load();
  return s;
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  tearDown(() => applyReconTheme(0));

  test("the Recon's theme, read off its console: its number and name; anything else is not one", () {
    final got = <(int, String)>[];
    Board.onTheme = (n, name) => got.add((n, name));
    addTearDown(() => Board.onTheme = null);
    final b = Board();
    b.feed(
      'OK theme 2 NEON accent #FF3CF0 title #3CE6FF (1 RECON 2 NEON 3 SYNTH 4 GRID 5 MIAMI 6 ICE 7 PLASMA 8 ABYSS 9 AURORA 10 COBALT 11 OUTRUN 12 BLACKLIGHT)',
    );
    b.feed('OK theme 12 BLACKLIGHT accent #B464FF title #78FFFF (1 RECON 2 NEON)');
    b.feed('OK theme');
    b.feed('OK theme x NEON');
    b.feed('OK theme 3');
    b.feed('ERR usage: theme [1-12 | name] (1 RECON 2 NEON)');
    expect(got, [(2, 'NEON'), (12, 'BLACKLIGHT')]);
    expect(b.lines.items.where((l) => l.line.startsWith('OK theme 2 NEON')), hasLength(1), reason: 'still in the console');
  });

  test('following the Recon: the app wears the theme it says and keeps it; one the app does not have, '
      'or the switch off, changes nothing', () async {
    final s = await _settings();
    expect(s.themeFollow, isTrue, reason: 'on at first');
    followReconTheme(s, 'NEON');
    expect(reconTheme.value, 1);
    expect(C.accent, reconThemes[1].accent);
    expect(s.theme, 'NEON', reason: 'kept for the next launch');
    await s.save();
    final again = Settings();
    await again.load();
    expect(again.theme, 'NEON');
    // a later firmware's theme the app does not have
    followReconTheme(s, 'NOVA');
    expect(reconTheme.value, 1);
    expect(s.theme, 'NEON');
    // the name in any case
    followReconTheme(s, 'synth');
    expect(reconTheme.value, 2);
    expect(s.theme, 'SYNTH');
    // not following: the app keeps its own
    s.themeFollow = false;
    followReconTheme(s, 'GRID');
    expect(reconTheme.value, 2);
    expect(s.theme, 'SYNTH');
  });

  test('a pick in the app goes to the linked Recon, by its number, only while the app follows it; '
      'the Recon asked for its own', () async {
    final s = await _settings();
    final sent = <String>[];
    Future<bool> send(String line) async {
      sent.add(line);
      return true;
    }

    pickAppTheme(s, 4, send: send);
    expect(reconTheme.value, 4);
    expect(s.theme, 'MIAMI');
    expect(sent, ['theme 5'], reason: 'the Recon numbers its themes from 1');
    // the Recon's answer: the theme the app already wears
    followReconTheme(s, 'MIAMI');
    expect(reconTheme.value, 4);
    s.themeFollow = false;
    pickAppTheme(s, 11, send: send);
    expect(reconTheme.value, 11);
    expect(s.theme, 'BLACKLIGHT');
    expect(sent, ['theme 5'], reason: 'not following: the Recon keeps its own');
    expect(await askReconTheme(send: send), isTrue);
    expect(sent.last, 'theme');
  });

  test('no Recon linked: nothing goes out', () async {
    expect(Board.I.family, isNot(BoardFamily.recon));
    expect(await askReconTheme(), isFalse);
  });

  test('Settings keeps Follow the Recon: on at first, off after a restart once turned off', () async {
    final s = await _settings();
    expect(s.themeFollow, isTrue);
    s.themeFollow = false;
    await s.save();
    final again = Settings();
    await again.load();
    expect(again.themeFollow, isFalse);
  });
}
