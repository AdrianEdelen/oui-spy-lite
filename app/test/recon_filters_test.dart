// The Recon's filter lists: Flock-You's prefixes and the Detector's filters.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/recon_ctl.dart';

void main() {
  test('flock ouis and det filters become lists at their OK', () {
    final c = ReconCtl();
    c.parse('FLOCKOUI {"i":0,"oui":"70:c9:4e","on":true,"hits":12}', 1);
    c.parse('FLOCKOUI {"i":1,"oui":"3c:91:80","on":false,"hits":0}', 1);
    expect(c.flockOuis, isEmpty); // not until the list ends
    c.parse('OK flock ouis 34 (1 off)', 1);
    expect(c.flockOuis.length, 2);
    expect(c.flockOuis.first.oui, '70:C9:4E');
    expect(c.flockOuis.first.hits, 12);
    expect(c.flockOuis[1].on, isFalse);

    c.parse('DETFLT {"i":0,"type":1,"id":"AABBCCDDEEFF","desc":"That one"}', 2);
    c.parse('OK det filters 1', 2);
    expect(c.detFilterList.single.desc, 'That one');
    expect(c.detFilterList.single.type, 1);

    c.parse('ERR det not running', 3);
    expect(c.detFilterList, isEmpty);
    expect(c.detFiltersErr, contains('not running'));
    c.parse('DETFLT {"i":0,"type":0,"id":"B4E3F9","desc":""}', 4);
    c.parse('OK det filters 1', 4);
    expect(c.detFiltersErr, isEmpty);
    expect(c.detFilterList.single.id, 'B4E3F9');
  });
}
