BOUNCE — beta 0.1
Cuicui Instruments — www.cuicui-instruments.com

Balls bounce on a line you shape, and every hit plays a note. Bounce makes no
sound itself: it is a MIDI effect. It sends notes to the instrument after it.

This is a beta: please expect rough edges, and tell us what you find.
Projects saved with it may not reopen the same way in later versions.


INSTALL (macOS 13.3 or later, Apple Silicon and Intel Macs)

  1. Drag  Bounce.vst3       onto  "VST3 folder"
  2. Drag  Bounce.component  onto  "AU (Components) folder"
  3. Drag  Bounce.app        onto  "Applications"   (to use it without a DAW)

  macOS asks for your password for steps 1 and 2 (they install for every user
  on this Mac). You only need the formats your music software uses: Logic and
  GarageBand use AU; Ableton Live, Reaper, Bitwig and most others use VST3.

  Then restart your music software, or rescan its plug-ins, and look for
  "Bounce" by "Cuicui Instruments" among the MIDI effects.


WHERE IT GOES

  Logic         On a Software Instrument track, in the MIDI FX slot
                (Audio Units > Cuicui Instruments > Bounce). Any instrument
                in the Instrument slot plays its notes.
  Ableton Live  Drop Bounce on a MIDI track, before an instrument.
  Reaper        Put Bounce first in a track's FX chain, an instrument after it.
  Bitwig        Put Bounce before an instrument on an instrument track.

  Press play in your music software: the balls start from rest, and follow its
  tempo, stops and loops.

  The app on its own is silent in this beta: choose a MIDI output in its
  settings and send the notes to a synth.


PLAY

  Drag the line's points and handles to shape it (while stopped).
  Shapes       starting lines to begin from
  Balls        how many balls drop onto the line
  Gravity      how fast they fall (or Tempo lock: the fall in beats)
  Scale, Range which notes the line plays, from left to right
  Quantize     put the hits on a grid, with swing
  The preset menu in the header holds ten factory presets.

  Same line, same settings, same place in the song: the same notes, every time.
