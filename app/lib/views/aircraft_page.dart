import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'package:flutter/material.dart';
import 'package:url_launcher/url_launcher.dart';
import '../data/pluto_air.dart';
import '../theme.dart';
import 'air_map.dart';

void aircraftPage(BuildContext context, AirContact p, {AirFeed? feed}) {
  Navigator.of(context).push(
    MaterialPageRoute<void>(builder: (_) => AircraftPage(p, feed ?? AirFeed.I)),
  );
}

Map<String, String> aircraftRecord(String id, String json) {
  final aircraft = jsonDecode(json)['response']['aircraft'];
  if (aircraft is! Map || aircraft['mode_s']?.toString().toUpperCase() != id) {
    throw const FormatException();
  }
  final result = <String, String>{};
  for (final e in const {
    'registration': 'Registration',
    'manufacturer': 'Manufacturer',
    'type': 'Model',
    'icao_type': 'ICAO type',
    'registered_owner': 'Registered owner',
    'registered_owner_operator_flag_code': 'Operator code',
    'registered_owner_country_name': 'Country',
  }.entries) {
    final v = aircraft[e.key];
    if (v is String && v.trim().isNotEmpty) result[e.value] = v.trim();
  }
  if (result.isEmpty) throw const FormatException();
  return result;
}

Uri? aircraftPhoto(String id, String json) {
  final row = jsonDecode(json)['response']['aircraft'];
  if (row is! Map || row['mode_s']?.toString().toUpperCase() != id) return null;
  for (final key in ['url_photo', 'url_photo_thumbnail']) {
    final u = Uri.tryParse(row[key]?.toString() ?? '');
    if (u != null &&
        u.scheme == 'https' &&
        u.userInfo.isEmpty &&
        u.port == 443 &&
        const {
          'image.airport-data.com',
          'airport-data.com',
          'www.airport-data.com',
        }.contains(u.host) &&
        u.path.toLowerCase().endsWith('.jpg'))
      return u;
  }
  return null;
}

class AircraftPage extends StatefulWidget {
  const AircraftPage(this.initial, this.feed, {super.key});
  final AirContact initial;
  final AirFeed feed;
  @override
  State<AircraftPage> createState() => _AircraftPageState();
}

class _AircraftPageState extends State<AircraftPage> {
  static final _cache = <String, Map<String, String>>{};
  static final _photos = <String, Uri>{};
  @override
  void initState() {
    super.initState();
    if (widget.feed.autoLookup && !_cache.containsKey(id)) {
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (mounted) unawaited(lookup());
      });
    }
  }

  String get id => widget.initial.icao;
  bool loading = false;
  String? error;
  HttpClient? client;
  late AirContact last = widget.initial;
  late bool web = widget.feed.online;
  @override
  void dispose() {
    client?.close(force: true);
    super.dispose();
  }

  Future<void> lookup() async {
    if (loading) return;
    setState(() {
      loading = true;
      error = null;
    });
    final http = client = HttpClient()
      ..connectionTimeout = const Duration(seconds: 6);
    try {
      final req = await http.getUrl(
        Uri.https('api.adsbdb.com', '/v0/aircraft/$id'),
      );
      req.followRedirects = false;
      final res = await req.close().timeout(const Duration(seconds: 8));
      if (res.statusCode != 200) throw const FormatException();
      final bytes = await res
          .fold<List<int>>([], (data, chunk) {
            if (data.length + chunk.length > 65536) {
              throw const FormatException();
            }
            return data..addAll(chunk);
          })
          .timeout(const Duration(seconds: 8));
      final body = utf8.decode(bytes);
      final fields = aircraftRecord(id, body);
      final photo = aircraftPhoto(id, body);
      if (photo != null) _photos[id] = photo;
      if (_cache.length >= 128) _photos.remove(_cache.keys.first);
      if (_cache.length >= 128) _cache.remove(_cache.keys.first);
      _cache[id] = fields;
    } catch (_) {
      error = 'Registry unavailable or no match. Try Planespotters.';
    } finally {
      http.close(force: true);
      if (mounted) setState(() => loading = false);
    }
  }

  Future<void> external() async {
    try {
      if (await launchUrl(
        Uri.https('www.planespotters.net', '/hex/$id'),
        mode: LaunchMode.externalApplication,
      )) {
        return;
      }
    } catch (_) {}
    if (mounted) setState(() => error = 'Could not open Planespotters.');
  }

  Widget field(String k, String v) => Padding(
    padding: const EdgeInsets.symmetric(vertical: 5),
    child: Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Expanded(flex: 4, child: Text(k, style: T.meta)),
        Expanded(
          flex: 6,
          child: Text(
            v,
            textAlign: TextAlign.end,
            style: T.code.copyWith(color: C.text, fontSize: 13),
          ),
        ),
      ],
    ),
  );
  @override
  Widget build(BuildContext context) {
    final f = widget.feed;
    return Scaffold(
      appBar: AppBar(title: Text('ADS-B · $id')),
      body: SafeArea(
        child: ListenableBuilder(
          listenable: f,
          builder: (_, _) {
            final current = f.traffic.contacts[id];
            if (current != null) {
              last = current;
              web = f.online;
            }
            final p = last;
            final flagged = f.watched.contains(id);
            final info = _cache[id];
            final live = current != null && f.connected;
            final position = live && f.hasPosition(p);
            return ListView(
              padding: const EdgeInsets.all(16),
              children: [
                Row(
                  children: [
                    AirIcon(p),
                    const SizedBox(width: 10),
                    Expanded(
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Text(
                            p.label,
                            style: T.code.copyWith(
                              fontSize: 20,
                              color: C.text,
                              fontWeight: FontWeight.bold,
                            ),
                          ),
                          Text(
                            live
                                ? '${web ? 'adsb.lol' : 'Pluto USB'} · ${(f.now - p.seen) ~/ 1000}s ago'
                                : 'Last known · Signal lost',
                            style: T.meta,
                          ),
                        ],
                      ),
                    ),
                    IconButton(
                      tooltip: flagged ? 'Unflag' : 'Flag',
                      icon: Icon(
                        flagged ? PhF.flag : Ph.flag,
                        color: flagged ? C.hot : C.soft,
                      ),
                      onPressed: () {
                        if (!f.watched.remove(id)) f.watched.add(id);
                        f.save();
                      },
                    ),
                  ],
                ),
                if (live &&
                    p.emergency.isNotEmpty &&
                    f.now - p.emergencyAt < 30000)
                  Text(p.emergency, style: T.code.copyWith(color: C.hot)),
                const Divider(),
                field('Category', p.category),
                if (f.tags.containsKey(id)) field('Your tag', f.tags[id]!),
                if (p.altitude != null) field('Altitude', '${p.altitude} ft'),
                if (p.speed != null) field('Ground speed', '${p.speed} kt'),
                if (p.track != null) field('Track', '${p.track}°'),
                if (p.vertical != null)
                  field('Vertical rate', '${p.vertical} ft/min'),
                field(
                  position ? 'Position' : 'Last position',
                  p.latitude == null
                      ? 'No fix'
                      : '${p.latitude!.toStringAsFixed(5)}, ${p.longitude!.toStringAsFixed(5)}',
                ),
                if (!web) field('Messages', '${p.messages}'),
                const Divider(),
                if (_photos[id] case final photo?)
                  Image.network(
                    photo.toString(),
                    height: 175,
                    fit: BoxFit.contain,
                    cacheWidth: 720,
                    semanticLabel: 'Aircraft photo from Airport-Data',
                    errorBuilder: (_, _, _) => const SizedBox.shrink(),
                  ),
                if (info != null) ...[
                  Text(
                    'adsbdb · Registry  /  Airport-Data · Photos',
                    style: T.meta,
                  ),
                  for (final e in info.entries) field(e.key, e.value),
                ] else ...[
                  OutlinedButton.icon(
                    onPressed: loading ? null : lookup,
                    icon: const Icon(Icons.search),
                    label: Text(loading ? 'Looking up…' : 'Look up aircraft'),
                  ),
                  Text(
                    'Sends the ICAO address to adsbdb. Registry records can be outdated.',
                    style: T.meta,
                  ),
                ],
                if (error != null)
                  Text(error!, style: T.meta.copyWith(color: C.amber)),
                TextButton.icon(
                  onPressed: external,
                  icon: const Icon(Icons.open_in_new),
                  label: const Text('Photos and history on Planespotters'),
                ),
              ],
            );
          },
        ),
      ),
    );
  }
}
