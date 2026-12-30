# Stem, Desk, Return, Booth: a mixer in separate modules

Built 2026-12-29, no longer hidden from 2026-12-30. A mixer whose channel strips are modules of their own and
find their master without cables and without touching it, so a submix can sit beside
the modules it belongs to.

| Module | HP | What it is |
|---|---|---|
| **Stem** | 4 to 32 | One to eight channel strips, 4 HP each: stereo in, sends A B C, PRE, MUTE, SOLO, PAN, LEVEL |
| **Return** | 4 | One send of a Desk, out to an effect and back |
| **Desk** | 10 | The sum of its Stems and Returns, with outputs and a recorder. A Desk can go to another Desk, which makes it a submix |
| **Booth** | 8 | Filter, compressor and limiter on a Desk's mix |

## The link (`src/mix-link.hpp`)

Every mixer module in one engine joins a `Net` in `onAdd` and leaves it in
`onRemove`. Rack runs both under its exclusive engine lock, so no `process()` is
running while the lists change.

Audio crosses in a `Slot`: two cells, written on even and odd frames, and read on
the frame after. Rack finishes every module's frame before starting the next one, so
the cell being read is never the one being written, whatever the number of engine
threads and whatever order the modules run in. The delay is one sample, the same as a
cable. A module that is bypassed or gone leaves an old frame number behind and reads
as nothing. `tools/mixer-harness.cpp` checks this with four threads, under
ThreadSanitizer as well.

A Desk has its own number (`uid`) because Rack replaces module ids on paste. When a
Desk is pasted beside the original it gets a new number, and the modules pasted with
it are moved to the copy (`Net::settle`); a Stem duplicated on its own stays with the
original's Desk.

- `want` is the Desk the user chose, `link` the one the audio is using. A change is
  5 ms out, the new link, 5 ms in.
- A Stem whose Desk is deleted goes to the main Desk, and back if the delete is undone.
- The first Desk goes nowhere; a later one starts out going to the first.
- A ring of Desks goes nowhere (`parentOf` has a guard, and the menu disables it).
- A new module goes to its neighbour's Desk until something is patched into it. After
  that it can be dragged anywhere and stays linked. Rack's View > Lock module
  positions locks the whole rack; there is no lock for one module.

## Lanes

Dragging a Stem's right-hand edge opens more lanes, up to eight (also in the menu). Each
is a whole strip: its own name, Desk, sends, SOLO, meter, jacks and row in the Desk's
list. A new lane goes to the same Desk as the one before it until something is patched
into it.

- Wider, it pushes what stands to its right along, using up any gap first. Narrower, the
  modules that touch it there come back with its edge. A drag is one undo step, and does
  nothing while the rack's module positions are locked.
- A lane with a cable in it cannot be closed. A closed lane is silent and keeps its
  settings, name and Desk, and they are saved, for when it is opened again.
- Every Stem joins the `Net` with all eight lanes, because the lists can only change with
  the engine stopped; `StemNode::on` says which are open.
- Params, inputs and lights are numbered so that the first lane has the enum's own
  numbers and the other seven follow (`Stem::at`). A control added later has to go after
  all of them.

## Sends

Post-fader unless PRE is on. MUTE and PAN apply either way. A submix passes its sends
on to the Desk it goes to, unless it has a Return for that letter itself. LEVEL on a
submix also turns down the sends it passes on, except PRE ones, which only its MUTE
stops. One Return per letter per Desk: the first one is used for passing on.

Return's MUTE stops what comes back, not what is sent.

## Solo

SOLO is on every Stem and Desk and works within one mixer: a main Desk and everything
that reaches it. While anything there is soloed, a Stem is heard only if it is soloed
itself or a submix it goes through is. A Stem that is not heard sends nothing either,
PRE or not. Returns are always heard, so a soloed Stem keeps its effects. MUTE wins
over SOLO. The change takes the same 5 ms as MUTE, and a soloed Stem or submix that is
bypassed or deleted lets the others through again.

A submix has a menu item, **SOLO in this submix silences**: the rest of the mixer (the
default) or only the rest of this submix. With the second, a Stem or submix soloed inside
it leaves everything outside it playing (`DeskNode::soloLocal`; `Net::soloScope` is the
Desk a SOLO reaches up to). A SOLO in the main mix still silences the submix, and the
submix's own SOLO still silences the rest of the main mix.

The main Desk's SOLO is lit while anything in its mixer is soloed, and pressing it
turns every SOLO off (one undo step). It never silences anything. In a Desk's list a
soloed row has an orange S, and a silenced row is grey.

## Booth

Reads the Desk's mix and hands it back before the Desk's LEVEL: filter (left lowpass,
right highpass, off in the middle), compressor (stereo-linked, 6 dB knee, smooth
decoupled peak detector), GAIN. LIMIT is run by the Desk after its LEVEL, so neither
the outputs nor a recording pass 9.9 V. 0 dB is 10 V. One Booth per Desk.

## Recording (`src/wav-recorder.hpp`)

REC never asks where. Files go to `<Rack user folder>/SignalFunctionSet/recordings`,
named after the patch, the Desk and the time; the menu can choose another folder and
16-bit, 24-bit (default) or 32-bit float, for every Desk in every patch
(`desk.json`). The audio thread fills a ring and a writer thread owns the file, whose
header is brought up to date every second, so a crash loses a second at most. Files
are split before 4 GB.

## The look

The first version had a solid colour block for the name and dark screens for the
meters. The user turned it down (2026-12-29) and asked for it to be done against the
background. LEVEL is a 33 mm fader (`mix::Fader`, Rack's own slider made longer) at the
same place on Stem, Return and Desk, with 0 dB marked beside it. Stem and Return have no
logo, for the room. Titles, names and link lines
are level on all four, at the height a Stem needs (2.54 mm above the plugin's usual). There is no screen on any of the four now: names are written on a ruled
line, meters are grey bars with the top 6 dB in orange, and a Desk's colour is only a
dot, beside its own name and beside every "to ..." line that points at it. Colours are
`mix::pal()`, light and dark. Stem and Return share their rows, so Return's A B C are
level with a Stem's three send knobs, MUTE with MUTE, and LEVEL with LEVEL.

Where two mixer modules touch they share one border line instead of showing both
panels' own (`mix::Panel`, `mix::Border`): the left one leaves out its right line. The
Desk's list is in rack order: Stems, submixes, Returns.

## Costs

8 Stems, a Desk, a Return and a Booth: about 0.5% of an M4 core at 48 kHz.

## Not done

- Recording each Stem to a file of its own.
- Muting or soloing from the Desk's list.
