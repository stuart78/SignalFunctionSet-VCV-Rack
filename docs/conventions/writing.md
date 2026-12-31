# Writing: tooltips, menus, manuals and docs

Anything a player reads (a param tooltip, a menu item, a screen label, a manual)
and anything a reader of this repo reads (design docs, CLAUDE.md, comments)
should say what happens in plain, literal terms.

## Say what physically happens; do not personify it

Do not give sound, air, surfaces or code verbs that make them sound like they
have intent or a ledger. These read as an AI's voice, not a person's:

- "the air takes the treble" → "drier air absorbs more high frequencies"
- "a vault that flexes takes the bass" → "a flexing vault absorbs low frequencies"
- "the walls pay for it", "you pay for it in CPU" → "it costs 2% more CPU"
- "the air takes over" → "above 500 Hz, air absorption sets the decay"
- "X eats the highs", "the tail swallows the attack" → say what is absorbed or masked

**`takes` and `pays` are red flags.** Use them only in their plain literal sense
("a trace takes 0.7 s", "the input takes a poly cable"). If the sentence uses
either one figuratively, rewrite it.

## Do not use "holds" as a verb

"Holds" is almost always imprecise. It can mean contains, stores, keeps, stays
at, has or lists, and the reader has to guess which. Use the verb that says
which:

- "the set holds 64 sequences" → "the set contains 64 sequences"
- "LOCK holds each lane on the pass" → "LOCK keeps each lane on the pass"
- "Channel 2 holds each note for 50%" → "Channel 2's gate is high for 50% of each note"

The same applies to "hold" and "held" used to mean contain or keep. Holding a
key or a mouse button down is literal and fine. The website's `npm run prose`
flags "holds".

## Sequences are not "drawn"

Notes and sequences are entered, edited, programmed or recorded. "Draw" is only
for a freehand line made with the mouse, as on Trace.

## Do not use "after" or "before" for a place in the signal path

"After Desk's level" reads as time, and it leaves the reader to work out
what the position means for the sound. Say what the control acts on, or what
the player will hear:

- "Limiter at 9.9 V, after Desk's level" → "Limiter (keeps Desk's output below 9.9 V)"
- "Sends come after the fader" → "Sends follow the fader"
- "Sends come before the fader" → "Sends ignore the fader"
- "Gain after the compressor" → "Make-up gain"

"After" and "before" are for time and order of events: "after a crash the cycle
starts again", "the pitch drops after the hit". Post-fader and pre-fader are
standard mixer terms and are fine. The website's `npm run prose` flags the
common cases.

## A module's name has no article

Use the bare name for a module, with no article: "Desk records its output",
"keeps Desk's output below 9.9 V", not "the Desk" or "a Desk". A word that tells
several copies apart is fine: "the main Desk", "a second Desk", "each Stem".

## Module descriptions

Say what the module is, in as few words as that needs: "Physical model of an
Indian hand harmonium." Do not list its parts or how it is played, and do not
add an adjective that is only sometimes true ("hand-pumped", when an LFO can
pump it).

## The other tells

The website's guide (`signalfunctionset-web/CLAUDE.md`, "Write plainspoken and
direct") lists the rest, and they apply here too: no setup-and-payoff
constructions ("X isn't just Y, it's Z"), no balanced two-part wrap-up sentences
("X does the work, Y makes it sing"), no hype adjectives, no "it's worth noting"
or "under the hood". Short declarative sentences; a period over a comma splice.

Tooltips in particular: a parameter name, then units or what the control does,
in a few literal words. "Humidity (drier air absorbs more high frequencies)",
not a slogan.
