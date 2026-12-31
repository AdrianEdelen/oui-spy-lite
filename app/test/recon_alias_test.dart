// Names set on the Recon's screen come in as ALIAS lines; the app sends `alias` back.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';

void main() {
  test('ALIAS lines reach the hook, set and cleared; bad ones are dropped', () {
    final got = <(String, String)>[];
    Board.onAlias = (m, n) => got.add((m, n));
    final b = Board();
    b.feed('ALIAS {"mac":"aa:bb:cc:dd:ee:ff","name":"Van"}');
    b.feed('ALIAS {"mac":"AA:BB:CC:DD:EE:FF","name":""}');
    b.feed('ALIAS {"mac":"short","name":"x"}');
    b.feed('ALIAS not json');
    expect(got, [('AA:BB:CC:DD:EE:FF', 'Van'), ('AA:BB:CC:DD:EE:FF', '')]);
    Board.onAlias = null;
  });

  test('the Recon\'s FAA switch is followed, from its OK line and its FAA report', () {
    final got = <bool>[];
    Board.onFaaAuto = got.add;
    final b = Board();
    b.feed('OK faa auto 0');
    b.feed('FAA {"auto":1,"found":2,"missing":0,"wait":0,"fail":0}');
    b.feed('FAA {"serial":"1581F","state":"found","make":"DJI","model":"Mini"}');
    b.feed('OK faa auto x');
    expect(got, [false, true]);
    Board.onFaaAuto = null;
  });

  test('the verbs', () {
    expect(ReconCmd.alias('aa:bb:cc:dd:ee:ff', ' Van 2 '), 'alias AA:BB:CC:DD:EE:FF Van 2');
    expect(ReconCmd.alias('AA:BB:CC:DD:EE:FF', ''), 'alias AA:BB:CC:DD:EE:FF -');
    expect(ReconCmd.faaAuto(true), 'faa auto 1');
    expect(ReconCmd.faaAuto(false), 'faa auto 0');
  });
}
