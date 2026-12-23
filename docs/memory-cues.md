# Memory cues: redesign and place in the rekordbox stack

Status: proposal, nothing here is implemented yet.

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

**Upstream** has two open PRs that take another route: #17321 puts memory cues
on hot cues 9 and up, and #17322 draws those as triangles. Reviewers objected
that Serato loops already use 9 to 16. One suggested a separate type, another
storing "is a memory cue" apart from the number. Nothing is decided.

## Proposed design

### Data

- Memory cues get their own type, `CueType::Memory = 19`, and never a hot cue
  number. Keeping 19 means existing databases work without a migration.
- A memory cue with an end is a memory loop. It is not a `Loop` without a pad.
- Two memory cues can't have the same start and end. Loading a track drops exact
  copies, as already happens for duplicate hot cues, and the next save removes
  them from the database. This repairs databases with repeated imports.
- No limit in Mixxx. Limits belong to the export formats.
- Label and color work as for hot cues. Without a color, the default is used.

This needs no change to the database schema.

### Main cue

- Import keeps *all* memory cues in the list and copies the first cue point to
  the main cue. It does this only if the main cue is unset or still at the
  first sound, so it never overwrites a choice made in Mixxx.
- Moving the main cue never changes a memory cue.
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

- A small triangle in the cue color, without a number, in the waveform and
  the overview. The label shows if there is one. A memory loop also gets a range.
- Clicking and right-clicking work as for hot cues, through the same marker code.
- The countdown to the next marker includes memory cues.
- One setting: show or hide.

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

Export writes at most 10 memory cues per track, the earliest first, and reports
how many were left out. Whether current players accept more has to be tested.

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
```

A goes before the writers so that no step of the stack exports memory cues as
hot cues. It stays above #112 so that the four import PRs don't have to wait for
an agreement about the new type. Its first commit contains no rekordbox code and
can be proposed to upstream on its own. Only #113 to #116 need rebasing. B, C
and E don't touch rekordbox files, so they can be reviewed at the same time.

### The features from the closed PRs

| Feature | Place |
| --- | --- |
| Real memory cues (#103) | A, B and C |
| Promotion preference (#26) | Dropped, see "Main cue" |
| Active loops (#103) | E. Starts looping when playback reaches it. Needs a new database column, so it is separate. |
| Permanent import (#101) | D, smaller than before, see below |
| Safe database reading (#102) | Mostly in #111 already: it reads without locking, checks whether the files changed meanwhile and tries again. No new PR. |
| Saved downbeats (#103) | Not in this stack. Upstream is designing downbeats (#16491), and they belong to all beat grids. Until then, export places the downbeat on the main cue. |

D, permanent import: a command that adds the selected tracks or playlists to the
Mixxx library, with their beat grid and cues, and creates the playlists. Doing
it again updates only tracks whose cues were not edited in Mixxx since. A track
whose files moved is handled by Mixxx's own relocation. The separate source
manager from #101 (add, locate, remove) is left out until someone needs it.

## Tests

- Rekordbox to Mixxx to rekordbox gives the same hot cues, memory cues, memory
  loops, labels and colors, for USB, OneLibrary and XML.
- Loading a track twice does not change its cues.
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
