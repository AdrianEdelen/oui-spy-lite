// A mesh sensor node's firmware in the app (data/firmware.dart): its image, an ESP32-C6 build of
// kind sensor, is taken, and only onto a mesh sensor node (build stamp ending N); a C6 image of
// any other kind, a sensor build for another chip, one past its 1.25 MB slot are refused; no S3
// build ever goes onto a sensor node, nor a sensor build onto an S3 node.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/firmware.dart';
import 'package:ouispy_mesh/data/model.dart';

import 'fw_fixtures.dart';

FleetNode _node(String fw) => FleetNode({'id': '5E2A01', 'cfg': {'fw': fw}});

void main() {
  test('a sensor image: an ESP32-C6 build of kind sensor', () {
    final img = FwImage.parse(fwImage(kind: 'sensor', chip: chipEsp32c6, build: 'Nov 30 2026 16:40:28'));
    expect(img.kind, 'sensor');
    expect(img.chip, chipEsp32c6);
    expect(img.c5, isFalse);
    expect(img.build, 'Nov 30 2026 16:40:28');
    expect(fwKinds, contains('sensor'));
    expect(fwNames['sensor'], isNotEmpty);
    expect(fwAbout['sensor'], isNotEmpty);
  });

  test('refused: a C6 image of another kind, a sensor build for another chip, one past its slot', () {
    expect(() => FwImage.parse(fwImage(kind: 'skyspy', chip: chipEsp32c6)), throwsA(isA<FwError>()));
    expect(() => FwImage.parse(fwImage(kind: 'sensor', chip: chipEsp32s3)), throwsA(isA<FwError>()));
    expect(() => FwImage.parse(fwImage(kind: 'sensor', chip: chipEsp32c6, size: fwMaxSizeSensor + 1)), throwsA(isA<FwError>()));
    expect(FwImage.parse(fwImage(kind: 'sensor', chip: chipEsp32c6, size: fwMaxSizeSensor)).size, fwMaxSizeSensor);
  });

  test('onto a mesh sensor node only, and nothing else onto one', () {
    final sensor = FwImage.parse(fwImage(kind: 'sensor', chip: chipEsp32c6));
    expect(nodeKindOf('Nov30 16:40:28N'), 'sensor');
    expect(boardFamily('sensor'), 'c6');
    expect(boardOf('sensor'), contains('ESP32-C6'));
    expect(imageError(sensor, _node('Nov30 16:40:28N')), isNull);
    expect(imageError(sensor, _node('Nov05 20:55:40S')), contains('ESP32-C6'), reason: 'a Sky-Spy node is an S3');
    expect(imageError(sensor, _node('Nov24 18:57:23U')), isNotNull, reason: 'an OUI SPY board');
    expect(imageError(sensor, _node('Nov19 21:38:20R')), isNotNull, reason: 'a Recon');
    final skyspy = FwImage.parse(fwImage(kind: 'skyspy'));
    expect(imageError(skyspy, _node('Nov30 16:40:28N')), contains('ESP32-C6'), reason: 'no S3 build on a sensor node');
  });

  test('a sensor keeps its new build on hearing any node of its fleet: no home needed for it', () {
    expect(fwKeepsOnFleet('sensor'), isTrue);
    expect(fwKeepsOnFleet('detector'), isFalse);
    expect(fwKeepsOnFleet('reconblue'), isFalse);
    // a fleet with no home: the radar is told it is done, a detector that it needs the home
    final nodes = [
      FleetNode({'id': '5E2A01', 'online': true, 'age': 1, 'role': 'remote', 'cfg': {'fw': 'Nov30 18:14:44N'}}),
      FleetNode({'id': 'C0FFEE', 'online': true, 'age': 1, 'role': 'remote', 'cfg': {'fw': 'Nov30 18:14:44U'}}),
      FleetNode({'id': 'D37EC7', 'online': true, 'age': 1, 'role': 'remote', 'cfg': {'fw': 'Nov30 18:14:44'}}),
    ];
    expect(fwHomeHeard(nodes), isFalse);
    expect(fwDoneDetail(nodes, '5E2A01'), 'updated, rebooting into it');
    expect(fwDoneDetail(nodes, 'D37EC7'), contains('no home heard here now'));
  });
}
