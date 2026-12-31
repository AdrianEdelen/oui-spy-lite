// The sound key on a board (firmware lib/recon_shell/src/skey_link.cpp): the fleet key given to, or
// taken from, the board held next to it, by its buzzer, a Recon's microphone and the radio. A Recon or
// an OUI SPY gives; a Recon takes. What the board says of it, read here (recon_ctl.dart passes the
// lines on); views/sound_key_view.dart shows it and drives it.
//
// Lines read here:
//   SKEY {role, st, end, fp, have, heard, gbtn, hears, ch, mch, left, joined}   on every change of
//     step, and to a bare `skey`: role give | take | "" (none), st its step (below), end how it
//     ended (st done), fp the key's fingerprint (the giver's own; the taker's once one came), have
//     the taker's own key's, heard a giver heard, gbtn the giver needs its button pressed (it has
//     no microphone: an OUI SPY), hears a giving Recon hears the taker, ch the session's channel,
//     mch the giver's mesh channel, left seconds left (of the session, or of the taker's answer),
//     joined the key taken and the mesh on it.
//   OK skey give|take|stop|go|accept|decline ...   ERR skey: <why>   ERR usage: skey ...
//
// The key itself never comes into the app: only its fingerprint.

/// A step as the board names it (skey_link.cpp k_phase), by role. The giver: beep, check, press
/// (it cannot hear: its button sends), send. The taker: listen, heard, check, press (the giver's
/// button), key, ask. Both: idle, done.
class SoundKeyState {
  String role = '';
  String st = 'idle';
  String end = '';
  String fp = '', have = '';
  bool heard = false, giverButton = false, hears = false, joined = false;
  int ch = 0, meshCh = 0, left = 0;

  /// When the last SKEY line came (the board's clock), and when anything did (a line or a reply).
  double ts = 0, heardTs = 0;

  /// The board's last word on `skey`: `ERR skey: <why>` (lower case, as it prints it), and when.
  String err = '';
  double errTs = 0;

  /// Goes up with every line read here.
  int gen = 0;

  bool get giving => role == 'give';
  bool get running => role.isNotEmpty && st != 'idle' && st != 'done';
  bool get over => st == 'done';

  void clear() {
    role = end = fp = have = err = '';
    st = 'idle';
    heard = giverButton = hears = joined = false;
    ch = meshCh = left = 0;
    ts = heardTs = errTs = 0;
  }

  void line(Map<String, dynamic> j, double t) {
    String s(String k) => j[k] is String ? j[k] as String : '';
    int n(String k) => j[k] is num ? (j[k] as num).toInt() : 0;
    bool b(String k) => j[k] == 1 || j[k] == true;
    role = s('role');
    st = s('st').isEmpty ? 'idle' : s('st');
    end = s('end');
    fp = _fp(s('fp'));
    have = _fp(s('have'));
    heard = b('heard');
    giverButton = b('gbtn');
    hears = b('hears');
    joined = b('joined');
    ch = n('ch');
    meshCh = n('mch');
    left = n('left');
    ts = heardTs = t;
    gen++;
  }

  // a fingerprint as the board prints it: eight hex digits, "" none (all zeros: no key)
  static String _fp(String v) => v.length == 8 && v != '00000000' ? v.toUpperCase() : '';

  /// An answer to `skey` (`OK skey ...`, `ERR skey: ...`, `ERR usage: skey ...`).
  void answer(String l, double t) {
    heardTs = t;
    if (l.startsWith('ERR')) {
      final i = l.indexOf(':');
      err = i < 0 ? l.substring(3).trim() : l.substring(i + 1).trim();
      if (l.startsWith('ERR usage: skey')) err = 'its firmware gives no sound key';
      errTs = t;
    }
    gen++;
  }

  /// Seconds left at [now] (the board's clock), as the last line counted them.
  int leftAt(double now) {
    final l = left - (now - ts).floor();
    return l < 0 ? 0 : l;
  }

  // ------------------------------------------------------------------ what it says (as the Recon's
  // own screen does, app_skey.cpp title_of / hint_of)

  /// The steps as a strip, and the one under way (all of them: over).
  static const giveSteps = ['Beep', 'Answer', 'Send'];
  static const takeSteps = ['Listen', 'Heard', 'Check', 'Key', 'Take'];
  List<String> get steps => giving ? giveSteps : takeSteps;
  int get stepAt => giving
      ? switch (st) {
          'beep' => 0,
          'check' || 'press' => 1,
          'send' => 2,
          _ => 3,
        }
      : switch (st) {
          'listen' => 0,
          'heard' => 1,
          'check' => 2,
          'press' || 'key' => 3,
          'ask' => 4,
          _ => 5,
        };

  bool get sameKey => have.isNotEmpty && have == fp;

  /// What it is doing now, or how it ended.
  String get title {
    if (giving) {
      switch (st) {
        case 'beep':
          return 'Giving';
        case 'check':
          return 'A Recon answered';
        case 'press':
          return 'Press Send';
        case 'send':
          return 'Sending the key';
      }
    } else {
      switch (st) {
        case 'listen':
          return 'Listening';
        case 'heard':
          return giverButton ? 'Heard the giver' : 'Heard a Recon';
        case 'check':
          return 'Checking keys';
        case 'press':
          return "Press the giver's button";
        case 'key':
          return 'Key coming';
        case 'ask':
          return sameKey ? 'The same key' : 'Take this key?';
      }
    }
    return switch (end) {
      'given' => 'Key given',
      'taken' => joined ? 'Key set' : 'Key refused',
      'declined' => 'Not taken',
      'timed out' => giving || heard ? 'No answer' : 'Nothing heard',
      'stopped' || '' => 'Stopped',
      'two givers' => 'Two givers heard',
      'two takers' => 'Two takers',
      'someone else answered' => 'Another board answered',
      'the key went to another board' => 'The key went elsewhere',
      'aborted' => 'The other side stopped',
      'bad key exchange' => 'The keys did not check',
      'not a fleet key' => 'Not a fleet key',
      'the microphone stopped' => 'The microphone stopped',
      _ => 'Over',
    };
  }

  /// What to do now, or what the end means; [named] the board giving (Recon, OUI SPY).
  String hint(String named) {
    if (giving) {
      switch (st) {
        case 'beep':
          return 'Hold the Recon that takes it next to this $named, on its Take screen (Mesh > Security > Sound key)';
        case 'check':
          return 'Its screen shows this key before it takes it';
        case 'press':
          return named == 'OUI SPY'
              ? "The Recon says to press: Send gives it the key, as a short press of the OUI SPY's button does"
              : 'The other Recon says to press: Send gives it the key';
        case 'send':
          return 'The other Recon shows this key: take it there';
      }
    } else {
      switch (st) {
        case 'listen':
          return "Give on the other Recon, or hold the OUI SPY's button 2 s";
        case 'heard':
        case 'check':
          return "The two boards check each other's keys over the radio";
        case 'press':
          return "One press on the board that beeped sends the key: the OUI SPY's button, or Send on a Recon";
        case 'key':
          return 'Sealed for this Recon alone';
        case 'ask':
          if (sameKey) return 'This Recon has it already';
          return have.isNotEmpty ? 'Same as on the giver? It replaces $have' : 'Same as on the giver? The mesh then joins channel $meshCh';
      }
    }
    return switch (end) {
      'given' => 'The other Recon has the key',
      'taken' => joined ? 'The mesh is on it, channel $meshCh' : 'Nothing changed',
      'declined' => 'Nothing changed',
      'timed out' => 'Hold the boards closer, in a quiet spot, and try again',
      'two givers' => 'One giver at a time: the other out of earshot',
      'two takers' => 'One taker at a time: the other out of earshot',
      'someone else answered' => "The giver answered another board: don't press its button",
      'the key went to another board' => 'Another board got the key: make a new fleet key for the fleet',
      'aborted' || 'bad key exchange' || 'not a fleet key' || 'the microphone stopped' => 'Nothing changed. Try again',
      _ => '',
    };
  }

  /// How it reads: under way, a question, done well, a warning, gone wrong.
  SoundKeyTone get tone {
    if (running) return st == 'ask' ? SoundKeyTone.ask : SoundKeyTone.going;
    return switch (end) {
      'given' => SoundKeyTone.good,
      'taken' => joined ? SoundKeyTone.good : SoundKeyTone.bad,
      'declined' || 'stopped' || '' => SoundKeyTone.ask,
      'timed out' || 'two givers' || 'two takers' || 'aborted' => SoundKeyTone.warn,
      _ => SoundKeyTone.bad,
    };
  }
}

enum SoundKeyTone { going, ask, good, warn, bad }
