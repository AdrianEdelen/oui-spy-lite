// Fahrenheit or Celsius (data/temp_unit.dart), the same on the app's Grove views as on the linked
// Recon's screen: the Recon's `OK tempunit F|C` read off its console; the app showing what it says
// and keeping it for the next launch; a pick in the app sent to the Recon (`tempunit f|c`); the
// Recon asked for its own when it links; nothing sent with no Recon linked; Fahrenheit at first;
// the numbers as the views write them.
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/temp_unit.dart';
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
  tearDown(() => tempFahrenheit.value = true);

  test("the Recon's unit, read off its console: F or C; anything else is not one", () {
    final got = <bool>[];
    Board.onTempUnit = got.add;
    addTearDown(() => Board.onTempUnit = null);
    final b = Board();
    b.feed('OK tempunit C');
    b.feed('OK tempunit F');
    b.feed('OK tempunit');
    b.feed('OK tempunit K');
    b.feed('ERR usage: tempunit [f|c]');
    expect(got, [false, true]);
    expect(b.lines.items.where((l) => l.line == 'OK tempunit C'), hasLength(1), reason: 'still in the console');
  });

  test('the Recon says its unit: the app shows it and keeps it for the next launch', () async {
    final s = await _settings();
    expect(s.tempF, isTrue, reason: 'Fahrenheit at first');
    expect(tempFahrenheit.value, isTrue);
    followReconTempUnit(s, false);
    expect(tempFahrenheit.value, isFalse);
    expect(s.tempF, isFalse);
    await s.save();
    final again = Settings();
    await again.load();
    expect(again.tempF, isFalse, reason: 'kept');
    followReconTempUnit(s, true);
    expect(tempFahrenheit.value, isTrue);
    expect(s.tempF, isTrue);
  });

  test('a pick in the app goes to the linked Recon; the Recon asked for its own', () async {
    final s = await _settings();
    final sent = <String>[];
    Future<bool> send(String line) async {
      sent.add(line);
      return true;
    }

    pickTempUnit(s, false, send: send);
    expect(tempFahrenheit.value, isFalse);
    expect(s.tempF, isFalse);
    pickTempUnit(s, true, send: send);
    expect(tempFahrenheit.value, isTrue);
    // a view drawn on its own (no app): shown, nothing kept
    pickTempUnit(null, false, send: send);
    expect(tempFahrenheit.value, isFalse);
    expect(s.tempF, isTrue);
    expect(sent, ['tempunit c', 'tempunit f', 'tempunit c']);
    expect(await askReconTempUnit(send: send), isTrue);
    expect(sent.last, 'tempunit');
    expect(ReconCmd.tempUnit, 'tempunit');
    expect(ReconCmd.tempUnitSet(true), 'tempunit f');
  });

  test('no Recon linked: nothing goes out', () async {
    expect(Board.I.family, isNot(BoardFamily.recon));
    expect(await askReconTempUnit(), isFalse);
  });

  test('the numbers as the views write them', () {
    expect(tempText(22.4), '72.3 °F');
    expect(tempText(22.4, f: false), '22.4 °C');
    expect(tempText(-40), '-40.0 °F');
    expect(tempText(100), '212.0 °F');
    expect(tempText(null), '--');
    expect(tempText(double.nan), '--');
    expect(tempIn(0), 32);
    expect(tempIn(0, f: false), 0);
    expect(tempSpan(1), closeTo(1.8, 1e-12));
    expect(tempSpan(1, f: false), 1);
    expect(tempUnit(), '°F');
    tempFahrenheit.value = false;
    expect(tempUnit(), '°C');
    expect(tempText(22.4), '22.4 °C');
    expect(tempKeys, {'t', 'obj', 'amb', 'tmax', 'tmin', 'tc', 'tp'});
  });
}
