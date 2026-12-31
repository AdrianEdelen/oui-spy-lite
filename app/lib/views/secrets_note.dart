// Under each login the app keeps (Home Assistant's, the MCP providers' keys, WiGLE's, the
// dashboard's): why it will not keep, when this computer's store for logins does not work (a
// Linux desktop with no keyring, a locked one; data/secrets.dart Secrets.problem). Nothing
// while it works.
import 'package:flutter/material.dart';

import '../data/secrets.dart';
import '../theme.dart';

class SecretsNote extends StatelessWidget {
  const SecretsNote({super.key, this.top = 10});

  /// Room above it, when it shows.
  final double top;

  @override
  Widget build(BuildContext context) => ValueListenableBuilder<String?>(
    valueListenable: Secrets.problem,
    builder: (c, why, _) => why == null
        ? const SizedBox.shrink()
        : Padding(
            padding: EdgeInsets.only(top: top),
            child: Row(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                const Padding(
                  padding: EdgeInsets.only(top: 1),
                  child: Icon(Ph.warning, color: C.amber, size: 16),
                ),
                const SizedBox(width: 8),
                Expanded(child: Text(why, style: T.meta.copyWith(color: C.amber, height: 1.4))),
              ],
            ),
          ),
  );
}
