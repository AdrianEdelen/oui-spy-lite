// The home link's send counters, as the board's TLM gives them (rb_mesh.cpp emitTelemetry):
// TX fail (txf) is every frame its ESP-NOW driver refused at send time (esp_now_send not
// ESP_OK), each tried 3 times before it is given up, so one frame counts up to 3. A refused
// frame never left the board: it is not a frame lost on the air. The firmware that says why
// (mesh.cpp meshTxWhy) adds: txfu, the refusals of a firmware update it was sending a node;
// txfm, of the other frames, those refused for want of room (ESP_ERR_ESPNOW_NO_MEM); txe, the
// last refusal's code; txd, the frames given up after their 3 tries; csince, the seconds the
// counters have run (since the board started, or `meshcount clear`, the Fleet card's Clear).

/// One TLM's send counters (the home map: [Model.home], every TLM key in it).
class TxFail {
  TxFail(Map<String, dynamic> h)
    : refused = _n(h['txf']) ?? 0,
      sent = _n(h['tx']) ?? 0,
      update = _n(h['txfu']) ?? 0,
      noRoom = _n(h['txfm']) ?? 0,
      givenUp = _n(h['txd']) ?? 0,
      lastErr = _n(h['txe']),
      countedS = _n(h['csince']),
      upS = _n(h['up']),
      explained = h.containsKey('txfu'),
      ours = const {'reconblue', 'ouispyblue', 'meshdetect'}.contains(h['kind']),
      meshUp = !h.containsKey('mesh') || h['mesh'] == 1 || h['mesh'] == true;

  final int refused, sent, update, noRoom, givenUp;

  /// The last refusal's esp_err_t (0 or null: none yet).
  final int? lastErr;

  /// The seconds counted (null: firmware from before, which counts from its start).
  final int? countedS;
  final int? upS;

  /// The board says why (firmware with meshTxWhy); the counters can be cleared on it too.
  final bool explained;

  /// The mesh is up: with it off the TLM reports every counter as 0 (nothing on the air).
  final bool meshUp;

  /// The board runs this app's firmware (a Recon, an OUI SPY on it): an update to it says why,
  /// and clears; a detector's firmware never does.
  final bool ours;

  /// The refusals neither of an update nor for want of room.
  int get other => refused - update - noRoom < 0 ? 0 : refused - update - noRoom;

  /// The counters run from the board's start: never cleared, or firmware from before. (A clear
  /// in the first seconds after a start reads as the start: the same thing to the eye.)
  bool get sinceStart => countedS == null || upS == null || countedS! >= upS! - 2;

  /// The seconds counted: [countedS], or the board's uptime on firmware from before.
  int? get counted => countedS ?? upS;
}

int? _n(Object? v) => v is num ? v.toInt() : null;

/// esp_now_send's refusals (esp_now.h, esp_wifi.h): its name and what it means on the mesh.
({String name, String means}) espNowRefusal(int code) => switch (code) {
  0x3065 => (name: 'ESP_ERR_ESPNOW_NOT_INIT', means: 'ESP-NOW not running: the mesh starting or stopping'),
  0x3066 => (name: 'ESP_ERR_ESPNOW_ARG', means: 'a frame the driver would not take'),
  0x3067 => (name: 'ESP_ERR_ESPNOW_NO_MEM', means: "no room in the driver's send buffer"),
  0x3068 => (name: 'ESP_ERR_ESPNOW_FULL', means: 'the peer list full'),
  0x3069 => (name: 'ESP_ERR_ESPNOW_NOT_FOUND', means: 'the broadcast peer missing'),
  0x306A => (name: 'ESP_ERR_ESPNOW_INTERNAL', means: "the driver's own error"),
  0x306B => (name: 'ESP_ERR_ESPNOW_EXIST', means: 'the peer there already'),
  0x306C => (name: 'ESP_ERR_ESPNOW_IF', means: "the Wi-Fi interface not the mesh's"),
  0x306D => (name: 'ESP_ERR_ESPNOW_CHAN', means: 'the radio off the mesh channel'),
  0x3001 => (name: 'ESP_ERR_WIFI_NOT_INIT', means: 'Wi-Fi not running'),
  0x3002 => (name: 'ESP_ERR_WIFI_NOT_STARTED', means: 'Wi-Fi not started'),
  0x3004 => (name: 'ESP_ERR_WIFI_IF', means: 'the Wi-Fi interface not ready'),
  0x3005 => (name: 'ESP_ERR_WIFI_MODE', means: 'the Wi-Fi mode wrong for sending'),
  0x3006 => (name: 'ESP_ERR_WIFI_STATE', means: "the Wi-Fi driver's state"),
  _ => (name: code < 0 ? '$code' : '0x${code.toRadixString(16).toUpperCase()}', means: 'a code this app does not know'),
};
