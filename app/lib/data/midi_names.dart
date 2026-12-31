// The names for M5Stack's Unit Synth and Unit MIDI (views/grove_midi.dart): General MIDI's instruments in
// their families of eight, the drums on the pads, the synthesizer's reverbs (a SAM2695's), the notes. The
// Recon has the same ones in capitals (the firmware's midi_core.h; test/grove_midi_test.dart holds the two
// to each other).

/// General MIDI's instruments, 1 to 128 as they are counted there ([midiProg]).
const midiProgs = <String>[
  'Grand piano', 'Bright piano', 'Electric grand', 'Honky-tonk', 'E-piano 1', 'E-piano 2', 'Harpsichord', 'Clavinet',
  'Celesta', 'Glockenspiel', 'Music box', 'Vibraphone', 'Marimba', 'Xylophone', 'Tubular bells', 'Dulcimer',
  'Drawbar organ', 'Perc organ', 'Rock organ', 'Church organ', 'Reed organ', 'Accordion', 'Harmonica', 'Bandoneon',
  'Nylon guitar', 'Steel guitar', 'Jazz guitar', 'Clean guitar', 'Muted guitar', 'Overdrive', 'Distortion', 'Harmonics',
  'Acoustic bass', 'Finger bass', 'Pick bass', 'Fretless bass', 'Slap bass 1', 'Slap bass 2', 'Synth bass 1', 'Synth bass 2',
  'Violin', 'Viola', 'Cello', 'Contrabass', 'Tremolo', 'Pizzicato', 'Harp', 'Timpani',
  'Strings 1', 'Strings 2', 'Syn strings 1', 'Syn strings 2', 'Choir aahs', 'Voice oohs', 'Synth voice', 'Orchestra hit',
  'Trumpet', 'Trombone', 'Tuba', 'Muted trumpet', 'French horn', 'Brass', 'Synth brass 1', 'Synth brass 2',
  'Soprano sax', 'Alto sax', 'Tenor sax', 'Baritone sax', 'Oboe', 'English horn', 'Bassoon', 'Clarinet',
  'Piccolo', 'Flute', 'Recorder', 'Pan flute', 'Blown bottle', 'Shakuhachi', 'Whistle', 'Ocarina',
  'Square lead', 'Saw lead', 'Calliope', 'Chiff lead', 'Charang', 'Voice lead', 'Fifths lead', 'Bass + lead',
  'New age pad', 'Warm pad', 'Polysynth', 'Choir pad', 'Bowed pad', 'Metal pad', 'Halo pad', 'Sweep pad',
  'Rain', 'Soundtrack', 'Crystal', 'Atmosphere', 'Brightness', 'Goblins', 'Echoes', 'Sci-fi',
  'Sitar', 'Banjo', 'Shamisen', 'Koto', 'Kalimba', 'Bagpipe', 'Fiddle', 'Shanai',
  'Tinkle bell', 'Agogo', 'Steel drums', 'Woodblock', 'Taiko', 'Melodic tom', 'Synth drum', 'Reverse cymbal',
  'Fret noise', 'Breath', 'Seashore', 'Bird', 'Telephone', 'Helicopter', 'Applause', 'Gunshot',
];

/// Their families, eight instruments each, in the same order.
const midiFams = <String>[
  'Piano', 'Chromatic percussion', 'Organ', 'Guitar', 'Bass', 'Strings', 'Ensemble', 'Brass',
  'Reed', 'Pipe', 'Synth lead', 'Synth pad', 'Synth effects', 'Ethnic', 'Percussive', 'Sound effects',
];

/// The synthesizer's reverbs: 0 none, 1 to 8.
const midiReverbs = <String>['Off', 'Room 1', 'Room 2', 'Room 3', 'Hall 1', 'Hall 2', 'Plate', 'Delay', 'Pan delay'];

/// The drum pads, in the Recon's order: General MIDI's notes on channel 10.
const midiPads = <(int, String)>[
  (36, 'Kick'), (38, 'Snare'), (42, 'Hi-hat'), (46, 'Open hat'),
  (39, 'Clap'), (45, 'Tom'), (49, 'Crash'), (56, 'Cowbell'),
];

/// Instrument [prog]'s name (1 to 128), '' for another number.
String midiProg(int prog) => prog >= 1 && prog <= midiProgs.length ? midiProgs[prog - 1] : '';

/// Reverb [r]'s name (0 to 8), '' for another number.
String midiReverb(int r) => r >= 0 && r < midiReverbs.length ? midiReverbs[r] : '';

const _notes = <String>['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];

/// Note [n]'s name (0 to 127): 60 is C4.
String midiNote(int n) => n >= 0 && n < 128 ? '${_notes[n % 12]}${n ~/ 12 - 1}' : '';

/// [n] is a black key.
bool midiBlack(int n) => const {1, 3, 6, 8, 10}.contains(n % 12);
