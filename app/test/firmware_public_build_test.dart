// A build that does not carry one of the Recon's images (tool/release.sh: a public one leaves out
// C5VRX, GPL-3.0, until its source is public) says, plainly, that the Recon's firmware comes with
// the Recon; any other build missing says it is not in this build.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/firmware.dart';

void main() {
  test("the Recon's image left out: its row says its firmware comes with the Recon", () {
    expect(fwNotBuiltIn('reconblue'), "The Recon's firmware comes with the Recon");
    for (final k in fwC5Kinds) {
      expect(fwNotBuiltIn(k), "The Recon's firmware comes with the Recon", reason: k);
    }
    for (final k in fwKinds.where((k) => k != 'reconblue')) {
      expect(fwNotBuiltIn(k), 'not in this build of the app', reason: k);
    }
  });
}
