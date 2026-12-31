// Settings > Vendor table: the table that names devices' makers and Bluetooth numbers
// (lookup.dart): how many MAC vendor blocks and Bluetooth names it holds, where from and when,
// and Update, which fetches the newest lists and builds a table on this phone or computer. Update
// runs only on a tap, and says how it is going and how it went here, in plain words; nothing pops
// up and nothing asks first.
import 'package:flutter/material.dart';

import '../data/desk.dart' show thisMachine;
import '../data/lookup.dart';
import '../theme.dart';

class VendorTableSettings extends StatelessWidget {
  const VendorTableSettings({super.key});

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Lookup.I,
    builder: (context, _) {
      final l = Lookup.I;
      final t = l.table;
      const n = Lookup.count;
      final mac = t?.macDate, bt = t?.btDate;
      return Group(
        title: 'Vendor table',
        children: [
          KV(
            'MAC vendors',
            t == null
                ? 'No table'
                : '${n(t.macBlocks)} blocks${t.macFrom.isEmpty ? '' : ' from ${t.macFrom}'}: ${n(t.ouis)} MA-L, ${n(t.ouis28)} MA-M, ${n(t.ouis36)} MA-S and IAB',
            icon: Ph.factory,
          ),
          if (t != null)
            KV(
              'Bluetooth',
              '${n(t.companies)} companies, ${n(t.uuids)} service UUIDs, ${n(t.appearances)} appearances'
                  '${t.btFrom.isEmpty ? '' : ' from the ${t.btFrom}'}'
                  // kept from an older table when the SIG's lists could not be fetched
                  '${bt != null && mac != null && ldbDay(bt) != ldbDay(mac) ? ', as of ${ldbDay(bt)}' : ''}',
              icon: Ph.bluetooth,
            ),
          if (t != null) KV('Date', '${mac == null ? 'Not said' : ldbDay(mac)}, ${l.updated ? 'updated on $thisMachine' : 'came with the app'}', icon: Ph.calendar),
          Tile(
            icon: Ph.cloudArrowDown,
            color: l.busy ? C.amber : C.accent,
            title: l.busy ? 'Updating' : 'Update',
            subtitle: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text(
                  'Downloads the newest lists from IEEE and the Bluetooth SIG and builds the table on $thisMachine. Only when you tap here.',
                  style: T.meta.copyWith(height: 1.4),
                ),
                if (l.status.isNotEmpty) ...[
                  const SizedBox(height: 4),
                  Text(l.status, style: T.meta.copyWith(height: 1.4, color: l.busy ? C.amber : (l.failed ? C.red : C.green))),
                ],
              ],
            ),
            trailing: l.busy ? SizedBox(width: 18, height: 18, child: CircularProgressIndicator(strokeWidth: 2, value: l.part, color: C.amber)) : null,
            onTap: l.busy ? null : l.update,
          ),
        ],
      );
    },
  );
}
