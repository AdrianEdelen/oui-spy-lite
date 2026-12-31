// The Recon on the phone's link as the fleet's hub (data/firmware.dart, local_mesh.dart):
// firmware for the other nodes goes through the board on the link whatever its mesh role
// (a remote Recon in the field included); the dashboard sends through its home. A node
// that took an update is told plainly whether a home is around to make it keep it. The
// home switch keeps the channel the board is on, and names any other home heard.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/firmware.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';

FleetNode node(String id, {bool home = false, bool heard = true, int? ch}) => FleetNode({
  'id': id,
  'is_home': home,
  'online': heard,
  'age': heard ? 2.0 : 600.0,
  if (ch != null) 'cfg': {'ch': ch},
});

void main() {
  group('which node sends firmware on (fwHub)', () {
    final fleet = [node('49709C'), node('A1B2C3'), node('D4E5F6', home: true)];

    test('on the phone\'s link: the board on it, a remote included, even with a home heard', () {
      expect(fwHub('49709C', fleet), '49709C');
      expect(fwHub('49709C', [node('49709C'), node('A1B2C3')]), '49709C', reason: 'no home in the field: the Recon still sends');
    });

    test('a link board that has not said which node it is: none yet', () {
      expect(fwHub('', fleet), isNull);
    });

    test('the dashboard: its home, or none', () {
      expect(fwHub(null, fleet), 'D4E5F6');
      expect(fwHub(null, [node('A1B2C3')]), isNull);
    });
  });

  group('what an updated node is told (fwDoneDetail)', () {
    test('a home heard: it keeps the update', () {
      expect(fwDoneDetail([node('49709C', home: true), node('A1B2C3')], 'A1B2C3'), 'updated, rebooting into it');
    });

    test('no home heard: it says the update holds only once a home is heard', () {
      for (final fleet in [
        [node('49709C'), node('A1B2C3')],
        [node('D4E5F6', home: true, heard: false), node('A1B2C3')],
        [node('A1B2C3', home: true)], // the node itself was the home
      ]) {
        final d = fwDoneDetail(fleet, 'A1B2C3');
        expect(d, contains('no home heard'));
        expect(d, contains('3 min'));
      }
    });
  });

  group('the home switch', () {
    test('it keeps the channel the board is on, else the home\'s, else none', () {
      expect(selfChannel([node('49709C', ch: 4), node('A1B2C3', ch: 9)], '49709C', const {}), 4);
      expect(selfChannel([node('49709C')], '49709C', const {'ch': 6}), 6);
      expect(selfChannel([node('49709C')], '49709C', const {}), isNull);
      expect(selfChannel([node('49709C', ch: 14)], '49709C', const {}), isNull, reason: 'mesh channels are 1 to 11');
    });

    test('the other homes heard: not itself, not one gone quiet', () {
      final fleet = [node('49709C', home: true), node('D4E5F6', home: true), node('BBBBBB', home: true, heard: false), node('A1B2C3')];
      expect([for (final n in otherHomes(fleet, '49709C')) n.id], ['D4E5F6']);
      expect(otherHomes([node('49709C', home: true), node('A1B2C3')], '49709C'), isEmpty);
    });
  });
}
