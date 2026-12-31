// The mesh detect (oui-spy-recon-blue/meshbridge): the OUI SPY build with a Meshtastic link. The app
// tells it by its build stamp's 'M' and its TLM kind "meshdetect", treats it as the OUI SPY build
// (every Unified Blue verb), lets either build go on over the other over the air (one key, one mesh
// setting between them), keeps every other image off it, and finds it by its Bluetooth name.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/ble_link.dart' show advertisesConsole;
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/firmware.dart';

void main() {
  test('its kind: from the build stamp, named, described, built', () {
    expect(nodeKindOf('Dec09 12:00:00M'), 'meshdetect');
    expect(kindFromFw('Dec09 12:00:00M'), meshDetectKind);
    expect(fwKinds, contains('meshdetect'));
    expect(fwNames['meshdetect'], isNotEmpty);
    expect(fwAbout['meshdetect'], isNotEmpty);
    expect(ouispyKindName(meshDetectKind), 'Mesh detect');
    expect(boardFamily('meshdetect'), 'xiao');
  });

  test('the OUI SPY build and the mesh detect go over each other; nothing else does', () {
    expect(boardError('meshdetect', 'Dec09 12:00:00U', 'A1B2C3'), isNull);
    expect(boardError('ouispyblue', 'Dec09 12:00:00M', 'A1B2C3'), isNull);
    expect(boardError('meshdetect', 'Dec09 12:00:00M', 'A1B2C3'), isNull);
    expect(boardError('meshdetect', 'Dec09 12:00:00S', 'A1B2C3'), isNotNull, reason: 'a Sky-Spy node: over USB');
    expect(boardError('detector', 'Dec09 12:00:00M', 'A1B2C3'), isNotNull, reason: 'the mesh build over a mesh detect: over USB');
    expect(boardError('meshdetect', 'Dec09 12:00:00R', 'A1B2C3'), isNotNull, reason: 'a Recon');
    expect(boardError('reconblue', 'Dec09 12:00:00M', 'A1B2C3'), isNotNull, reason: 'the Recon image');
  });

  test('it answers the Recon\'s verbs, as the OUI SPY build does', () {
    expect(isOuispyUnified(meshDetectKind), isTrue);
    expect(isOuispyUnified(ouispyBlueKind), isTrue);
    expect(isOuispyUnified('detector'), isFalse);
    expect(isOuispyUnifiedKind('meshdetect'), isTrue);
  });

  test('its Bluetooth name is a console board', () {
    expect(advertisesConsole('OUI-SPY MeshDet A1B2C3'), isTrue);
    expect(advertisesConsole('OUI-SPY A1B2C3'), isTrue);
    expect(advertisesConsole('OUI-SPY Link A1B2C3'), isFalse);
  });
}
