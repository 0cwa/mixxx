# Memory cues: redesign and place in the rekordbox stack

Status: implemented as draft PRs. A is #118, B #119, C #120, D #122 and E #121.
The export of active loops is #123, and its base branch `rekordbox/all-features`
contains everything else. All four legacy skins (LateNight, Deere, Tango, and
Shade) have buttons in #119 and markers in #120; both QML skins (LateNight QML
and the default QML skin) have buttons, markers, and menus in #124. Still open:
tests with a real player and real rekordbox data.

## What memory cues are

A DJ track has three different kinds of points:

| | Main cue | Hot cues | Memory cues |
| --- | --- | --- | --- |
| Purpose | Where CUE returns to | Jump and play instantly | Notes: "mix in here", "vocals end" |
| How many | One | One per pad | A list ordered by position |
| How reached | CUE button | Own pad | Previous / next |
| Changes while playing | All the time | Rarely | Rarely |

On a CDJ-3000 the MEMORY button saves the current cue point or loop. The CALL
buttons step to a saved one, and DELETE removes the one just called. The beat
countdown runs to the closest saved cue. With Auto Cue set to MEMORY, loading a
track sets the main cue to the first memory cue. The CDJ-900NXS manual says that
CALL also pauses the track. The older rekordbox manual allows 10 per track.

So a memory cue has no number, and the main cue is a *copy* of one, not one itself.

## What is wrong today

**Mixxx and the current stack (#109 to #116)** have no memory cues:

1. The first memory cue becomes the main cue. Setting a new cue point with
   CUE overwrites it, so it is lost.
2. The others become hot cues, numbered after the last used pad. The number
   differs per track, and exporting writes them back as *hot cues*.
   Importing and exporting a collection therefore changes it.
3. Every main cue is exported as a memory cue, including the ones Mixxx put at
   the first sound by itself.
4. The leftover temporary loop (a loop without a pad) is exported as a memory loop.
5. Memory cues made with the older fork branch are not exported at all.

**The older fork branch (`pr/combined-pr14-features`)** has a real memory cue
type (number 19), which was the right idea. Its problems are in the details:

1. Import adds all memory cues again on every load of a track.
2. The first memory cue is still turned into the main cue and missing from the list.
3. Memory loops are saved as loops without a pad. Mixxx uses exactly that for
   its temporary loop, and deletes it when that loop is removed.
4. Cues without a color become black.
5. The controls run inside the thread that reads audio from disk, through a
   custom command queue. They wait for disk reads and need about 640 lines.
6. The controls have names such as `seek_30s`.

**Upstream** has no agreed design yet. See the next section.

## What upstream has said

Checked on GitHub and the Mixxx Zulip on 2026-12-23.

| Source | What it means for this design |
| --- | --- |
| [#17321](https://github.com/mixxxdj/mixxx/pull/17321) and [#17322](https://github.com/mixxxdj/mixxx/pull/17322) put memory cues on hot cues 9 and up and draw them as triangles | Reviewers object: Serato loops already use 9 to 16. They want "is a memory cue" stored apart from the number, a list of use cases, very few settings, and no lock-in to one brand |
| [An abandoned branch](https://github.com/mixxxdj/mixxx/compare/main...andybest:mixxx:rekordbox-memory-cues) from January 2025 adds a separate cue type | Same idea as here, and its author still suggests it. A maintainer invited a PR on Zulip. It stopped because the older waveform markers needed workarounds |
| The first import, [#2543](https://github.com/mixxxdj/mixxx/pull/2543), used hot cues because losing cues was worse. A separate type was suggested and turned down in 2020 | The new argument is that rekordbox round trips and controllers with memory buttons now need it |
| [#17755](https://github.com/mixxxdj/mixxx/pull/17755), a DDJ-1000 mapping, imitates memory cues on hot cues 17 to 36 in its script | A third numbering scheme, and proof that mappings need real controls |
| [#3729](https://github.com/mixxxdj/mixxx/pull/3729) | An import must not delete cue types that the source doesn't contain |
| [Proposal 20](https://github.com/mixxxdj/proposals/pull/20), rekordbox USB export | Maintainers chose libdjinterop as the only export library on 2026-12-17, and Mixxx will not ship the OneLibrary key. See "Going upstream" |

A separate type without a number answers the main worry, a hot cue 1 that is
also marked as a memory cue: that state can't exist.

### Use cases

| Situation | Result |
| --- | --- |
| Rekordbox-style controller | Pads play hot cues, MEMORY and CALL use the memory cues |
| Serato-style controller | Pads 9 to 16 stay free for saved loops. Memory cues are visible, and can be copied to free pads |
| Changing controller brand | Copy in either direction, nothing is lost |
| Mouse only | Click a marker to jump, right-click to edit or copy |
| Track imported by an earlier Mixxx | Its hot cues stay as they are |
| Back to rekordbox | Memory cues are still memory cues |

## Proposed design

### Data

- Memory cues get their own type, `CueType::Memory`, and never a hot cue number.
  This fork keeps the value 19, so its existing databases work unchanged.
  Upstream's next free value is 9. If upstream picks another value than 19, this
  fork converts its cues once.
- A memory cue with an end is a memory loop. It is not a `Loop` without a pad.
- Two memory cues can't have the same start and end. Loading a track drops exact
  copies, as already happens for duplicate hot cues, and the next save removes
  them from the database. This repairs databases with repeated imports. A copy
  with another label or color is kept.
- No limit in Mixxx. Limits belong to the export formats.
- Label and color work as for hot cues. A cue without a color gets one fixed
  default color for memory cues, and export writes that color as "no color", so
  a round trip keeps it. Black, which older builds stored, is read as that color.

This needs no change to the database schema.

### Main cue

- Import keeps *all* memory cues in the list and copies the first cue point to
  the main cue. It does this only if the main cue is unset or still at the
  first sound, so it never overwrites a choice made in Mixxx.
- Moving the main cue never changes a memory cue.
- A source without memory cues leaves existing ones alone. Removing them is a
  separate entry in the track menu, next to the one for hot cues.
- The preference "promote first memory cue" (#26, upstream #17321) is then
  unnecessary, because nothing gets lost.

### Controls

They move into `CueControl`, next to the hot cues, using its existing locking.
The separate control, its command queue and the disk thread changes go away.

| Control | Action |
| --- | --- |
| `memory_cue_set` | Save the active loop, or else the play position (quantized) |
| `memory_cue_goto_next`, `_prev` | Jump, and keep playing if playing |
| `memory_cue_call_next`, `_prev` | As on a CDJ: jump, pause, and set the main cue there |
| `memory_cue_delete` | Delete the nearest one within a beat |

While playing, "previous" skips a cue passed less than 1.5 seconds ago, as
in the older branch. The old control names stay as aliases for existing mappings.

Saving the play position is a deliberate difference: a CDJ saves its cue point.
With the deck paused on its cue point both are the same.

### Display

- Markers read the cue list of the track. There are no numbered controls per
  memory cue, because those would bring back a limit and can't hold a label.
- A small triangle in the cue color, without a number, in the waveform and
  the overview. The label shows if there is one. A memory loop also gets a range.
- Clicking and right-clicking work as for hot cues, through the same marker code.
- The countdown to the next marker includes memory cues.
- One setting: show or hide. No settings for size, position or opacity.
- The older skins and the new QML interface are separate steps. QML is where
  upstream wants new interface work.

### Not locked in to one brand

- The cue menu gets "Copy to free hot cue" and "Copy to memory cue".
- The track menu gets "Copy memory cues to free hot cues" for several tracks,
  for controllers without memory cue buttons.

### Rekordbox mapping

| Mixxx | Rekordbox |
| --- | --- |
| Memory cue or loop | Memory cue or loop |
| Hot cue 1 to 16 | Hot cue A to P |
| Hot cue 17 and up | Memory cue, while there is room |
| Main cue | Memory cue, only if the track has none and it is not at the first sound |
| Loop without a pad | Not exported |

Export writes at most 10 memory cues per track, the earliest first, and writes
to the log how many were left out. Whether current players accept more has to be tested.

Mixxx cues that came from memory cues under the old import can't be told apart
from hot cues, so they are not converted automatically.

## Where everything goes

```text
#109 readers
 └ #110 XML import
    └ #111 OneLibrary import
       └ #112 desktop import
          └ A  memory cue type, and import into it        NEW
             ├ #113 writers                               changed: mapping above
             │  └ #114 USB export
             │     └ #115 OneLibrary export
             │        └ #116 XML export
             │           └ D  import into the library     NEW
             └ B  memory cue controls                     NEW
                └ C  markers, buttons and menus           NEW
                   └ E  active loops                      NEW

D and E are merged in rekordbox/all-features
 └ export of active loops                                 NEW
```

A goes before the writers so that no step of the stack exports memory cues as
hot cues. It stays above #112 so that the four import PRs don't have to wait for
an agreement about the new type. Its first commit contains no rekordbox code and
can be proposed to upstream on its own. Only #113 to #116 need rebasing. B and C
don't touch rekordbox files, so they can be reviewed at the same time. The last
commit of E reads the setting from rekordbox.

### The features from the closed PRs

| Feature | Place |
| --- | --- |
| Real memory cues (#103) | A, B and C |
| Promotion preference (#26) | Dropped, see "Main cue" |
| Active loops (#103) | E. Starts looping when playback reaches it. Needs a new database column, so it is separate. |
| Permanent import (#101) | D, smaller than before, see below |
| Safe database reading (#102) | Mostly in #111 already: it reads without locking, checks whether the files changed meanwhile and tries again. No new PR. |
| Saved downbeats (#103) | Not in this stack. Upstream is designing downbeats (#16491), and they belong to all beat grids. Until then, export places the downbeat on the main cue. |

D, permanent import: a command that adds a library, folder or playlist to the
Mixxx library, with their beat grid and cues, and creates the playlists. Doing
it again updates only tracks whose cues were not edited in Mixxx since. A track
whose files moved is handled by Mixxx's own relocation. The separate source
manager from #101 (add, locate, remove) is left out until someone needs it.

## Going upstream

1. **Agree first.** Open a short design document in
   [mixxxdj/proposals](https://github.com/mixxxdj/proposals), using the use cases
   above, and link it from #17322. Offer to work with the authors of #17322 and
   the 2025 branch.
2. **Then small PRs**, in this order: type and storage, rekordbox import, controls,
   markers. The first two are useful without any interface work.
3. **Active loops later.** They need a database column, and mixing them in would
   hold up the rest. Users do want them
   ([#16986](https://github.com/mixxxdj/mixxx/issues/16986)).
4. **Export goes through libdjinterop.** Its general interface has hot cues and
   loops but no memory cues, so that has to be added there. Proposal 20 plans to
   write the main cue as the first memory cue. The mapping above should be
   suggested there before it is built.

The writers in #113 to #115 are therefore for this fork only. The rekordbox
database keys are in #111, #112 and #115. Upstream wants users to supply the
OneLibrary key in the preferences, so those parts can't be proposed as they are.

## Tests

- Rekordbox to Mixxx to rekordbox gives the same hot cues, memory cues, memory
  loops, labels and colors, for USB, OneLibrary and XML.
- Loading a track twice does not change its cues.
- Importing from a source without memory cues keeps the existing ones.
- A memory cue without a color still has none after a round trip.
- Moving the main cue leaves the memory cues alone.
- Removing the temporary loop leaves memory loops alone.
- A database with repeated memory cues is repaired by loading and saving.
- Export to a real player: order, CALL, colors, and more than 10 memory cues.

## Sources

- CDJ-3000 manual, pages 51 to 57 and 74: cue points, MEMORY, CALL, Auto Cue, active loop
- [CDJ-900NXS manual](https://www.manualsdir.com/manuals/485733/pioneer-cdj-900nxs.html?page=25):
  CALL pauses the track, Auto Cue MEMORY
- [Rekordbox manual, 2011](https://c3.zzounds.com/media/REKORDBOX_OperatingInstructions1111-99d80b9bffcab3c2f9bdc89746478e67.pdf):
  10 cue or loop points per file
- Upstream [#17321](https://github.com/mixxxdj/mixxx/pull/17321),
  [#17322](https://github.com/mixxxdj/mixxx/pull/17322),
  [#16491](https://github.com/mixxxdj/mixxx/pull/16491)
