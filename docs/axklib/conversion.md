# Retained Directional Conversion

Conversion uses a common prepare, review and execute lifecycle. It does not
translate every sampler through a universal intermediate model. Each registered
direction owns its mapping, fidelity policy and supported destination profile.

| Profile | Select | Receive |
| --- | --- | --- |
| `yamaha.tx16w-to-a-series` | A TX16W source and an existing SFS volume | Reviewed Wave Data or supported hierarchy in the A-series destination |
| `nuedge.typhoon-to-a-series` | A native Typhoon sound disk or explicit disk set | Wave Data, or Programs and Sample Banks built from selected Performances and Voices in an existing SFS image |
| `yamaha.tx16w-to-a-series.floppy`, `.iso`, `.sfs` | Yamaha disk set and volume name | A new A-series 1,440 KiB floppy, ISO CD-ROM or partitioned SFS image |
| `nuedge.typhoon-to-a-series.floppy`, `.iso`, `.sfs` | Typhoon disk set and volume name | The corresponding new A-series image, using the Typhoon instrument mapper |
| `yamaha.a-series-to-tx16w.wave-disk` | Ordered Wave Data occurrences in one native A-series document | A new 720 KiB FAT12 disk of mono TX16W Waves |
| `yamaha.a-series-to-tx16w.wave-disk-set` | The same ordered Wave Data selection | One or more numbered 720 KiB FAT12 images, each containing whole Waves |

The Wave disk contains no Setup, playable Voice or Performance. No
profile edits an existing TX16W disk or writes to a physical floppy.
The Yamaha Wave-disk exporter does not author Typhoon disks.

In **axkdeck**, open an A-series image and choose **Image options (...) > Convert...**
for the whole image, or **Convert...** from a volume's context menu for just that
volume. Select the Waves to export, review the immediate preview, choose a
server file/folder or a download, and choose **Create disk image** (or **Create
disk set**). When the selected Waves exceed a single 720 KiB floppy (713 data
clusters) and single-disk mode has not been explicitly pinned in **Target
format**, **axkdeck** automatically switches to **TX16W · Yamaha Wave disk set**
and packs the Waves across numbered `DISK01.IMG`… floppies in selection order.
Fresh A-series media routes remain available through the converter API and file
clients.

The built-in profile list is the same for the file SDK and server. Each
descriptor (including its options schema and `outputKind`) comes from the registration used
to prepare that direction. Registering a native reader does not implicitly
offer a conversion. Direct converters can map native instruments without an
intermediate format. For Wave Data, a registered `WaveReaderAdapter` and
`WaveWriterAdapter` automatically contribute a direction: the reader resolves
the source selection and supplies bounded mono PCM and playback metadata; the
writer maps those Waves into its destination. Registering either adapter alone
does not produce a route. Selection controls belong to the reader and media
controls to the writer.

A profile's `route` is either null (no interactive editor is offered) or
describes its target label, medium, intents, required editor capabilities,
and priority. Match the source, destination, output kind and intent before
considering priority. An editor must support all required panels. Lower
priority numbers are preferred; a dialog without a route chooser must not
silently break a tie. Profile IDs identify registrations, not GUI components.

For a fresh A-series destination, append the full suffix to the source's
profile ID, for example `nuedge.typhoon-to-a-series.iso`. Supply `volumeName`
alongside the usual `mode` and optional `sourceObjectIds`. The SFS route also
requires a sector-aligned `sizeBytes`, `partitionCount` (1 to 8) and zero-based
`partitionIndex`. For example, `8388608`, `2`, `1` places the volume in the
second partition of a new 8 MiB disk. The requested image must fit the preparation
memory limit; a valid SFS geometry is not a promise that an 8 GiB image can be
materialized in the current process. No destination file is needed for preparation.

## Review And Execution

Preparation is read-only. An `EXISTING_IMAGE` profile inventories the target
and retains patches against its fingerprint. A `NEW_IMAGE` profile retains
complete image bytes instead; review reports their size and SHA-256.
`NEW_IMAGE_SET` retains a bounded, ordered collection of complete images.
None reruns mapping, resampling or encoding at execution.

The report identifies planned objects and native source occurrences, together
with destination names, slots, relationships, key ranges and waveform settings.
Mapping issues have these impacts:

- `EXACT`: directly representable semantics.
- `REPRESENTATION`: encoding or numbering changes without meaningful loss.
- `LOSS`: meaningful approximation or omission.
- `UNCERTAINTY`: unproven behavior or an explicit default.
- `BLOCKER`: conversion cannot safely proceed.

`BEST` reports losses and uncertainties as conversion notes. No acknowledgement
is required unless an issue includes a `decision` prompt: for example, creating
an audition Program from a Voice when there is no source Performance.
`STRICT` blocks loss and uncertainty instead. Neither mode bypasses missing/ambiguous references,
destination validation or sampler capacity admission. Equal source names or
payload bytes do not merge occurrences. Wave Data-only conversion is an explicit
TX16W option, not an automatic fallback for a broken hierarchy.

Plans expire after 15 minutes and are not persisted across server restarts.
The server admits at most 128 plans, 512 MiB per plan and 1 GiB across retained
payloads and pending preparation reservations. Opening a private source set
charges its decoded catalog during preparation. An already open document
reuses the workspace catalog; preparing one Wave does not reserve another
copy of the entire library. The plan retains its report, output, and source
leases for identity and revision checks, not the decoded catalog. Idle expiry releases
leases; no workspace access mutex remains locked while a user reviews a plan.

An accepted plan has one execution job. Repeated execution requests return that
job even with a different transport idempotency key. Failure and cancellation
never make a consumed plan reusable. Terminal plans release their buffers and
retain the accepted job identity for a further 15 minutes. A changed source,
destination or workspace revision requires a new plan.

For an existing destination, server execution uses the same guarded, journaled session commit as ordinary
mutations, including rollback, interrupted-write recovery and revision
publication. For a new image it publishes an owner-scoped download of the
raw image, or writes the exact reviewed bytes to the writable workspace
`file` selected in the prepare request. Neither path replaces a file, mutates
the source or increments its revision. Conversion
itself never owns device authorization or recovery.

## Generic HTTP Resources

All resources use the server's usual authorization and response envelopes.
Native identities include both `imageId` and `documentId`; the source and target
may be different documents in the same workspace.

| Request | Purpose |
| --- | --- |
| `GET /api/v1/conversion-profiles` | Available directions, options schemas and interactive route descriptors |
| `POST /api/v1/conversion-inspections` | Read a native source catalog and applicable profile IDs without an output or retained plan |
| `POST /api/v1/conversion-plans` | Submit a read-only preparation job |
| `GET /api/v1/conversion-plans/{planId}?offset=0&limit=200` | Owner-scoped plan and report page |
| `DELETE /api/v1/conversion-plans/{planId}` | Release an unsubmitted plan |
| `POST /api/v1/conversion-plans/{planId}/executions` | Submit or retrieve its one execution job |

Inspect with `source`, optional native `objectType`, zero-based `offset` and
`limit` (1 to 200). An explicit source set also requires `sourceFormat`.
The completed inspection job returns `documentId`, `sourceFormat`,
`profileIds`, and a page of native occurrences in `items` with the filtered
`total`. Keep the source and revision fixed while paging. This does not
prepare a conversion or reserve a destination.

Preparation uses `profileId`, `source`, `destination`, `options`, `fidelity` and
optional `capacityPolicy`. `source` is a revision-bound `DOCUMENT`, or a `SOURCES`
array of explicit `FILE`, `DIRECTORY` or admitted `UPLOAD` references. Physical
devices must first be opened as owned workspaces. For `EXISTING_IMAGE`,
`destination` contains the target document, `expectedRevision` and the
profile's `selection`. For the TX16W-to-A-series direction,
selection is `{ "kind": "EXISTING_VOLUME", "partitionIndex": 0, "volumeName": "Samples" }`.
Use `CREATE_VOLUME` to create and populate a named volume in the selected
partition in one transaction. A name collision is an error, not a merge. Options
include `"mode": "HIERARCHY"` or `"mode": "WAVE_DATA_ONLY"`. Omit
`options.sourceObjectIds` to plan the whole set. To plan a subset, supply a
nonempty array of unique IDs from selectable rows in the source catalog for
that mode. The profile includes required dependencies automatically.

For `NEW_IMAGE`, pass `"destination": {"kind": "NEW_IMAGE"}`, with no
destination session, selection or capacity policy. The completed execution
job contains `download.contentPath`; GET it as the same principal to receive
the bytes, not an archive wrapper. To publish on the server instead, include
the destination `file` (a writable-root FileRef) at preparation. An existing
output is never replaced. A completed job with `file` and a
`publication_durability_unconfirmed` warning means the file was published
but the directory sync failed. Report the warning; do not retry the write.
For the TX16W Wave disk use the public
document ID and Wave IDs from the source session in `options.documentId`
and `options.waveIds`. Use the same document and its current revision in
`source`. File-client IDs are not substitutes for session IDs.

For a `NEW_IMAGE_SET` route, pass `"destination": {"kind": "NEW_IMAGE_SET"}`,
or include `"directory"` (a writable-root `DirectoryRef`) to publish the numbered
floppy images and `manifest.json` directly into a server folder. Existing
non-empty directories are never replaced (an existing empty directory may be
populated atomically, matching other server directory exports). Review returns
an ordered `destination.members` array: each entry has `filename`, `sizeBytes`
and `sha256` (plus `directory` when server-folder publication was requested).
Without `directory`, execution publishes **one** owner-scoped TAR download, not
independent downloads. Its root contains the reviewed images and `manifest.json`
with the same ordered `members` and `profileId`. Read disk order from the
manifest, not the archive entry or directory order.

The preparation job result contains the plan ID and first report page. Fetch
remaining pages using `actionCount`, `issueCount` and, when a selectable source
catalog is available, `sourceCount`. Each collection is sliced at the same
offset. Rows in `sourceObjects` include the native occurrence ID, name, kind,
location, eligibility (`selectable`) and direct `dependencies` by ID.
Use these IDs from the same source binding, not names, for selection.
For execution, pass `{"acknowledgedIssueIds":[]}` when the plan has no decisions.
Otherwise pass exactly the IDs of confirmed `decision` prompts; note IDs,
duplicates and unknown IDs are rejected. Execution also requires an
`Idempotency-Key`. Keep the returned job identity until completion is confirmed.
After a lost submission response, retrieve the plan's `jobId`, then its status;
do not submit a newly prepared replacement write blindly.

The old sampler-specific TX16W inspection endpoint and
`import_tx16w_disk_set` alteration operation are removed, not aliases.

## Installed SDK And CLI

`<axklib/sdk/conversion.hpp>` is a C++17 installed facade. Discover directions
with `conversion_profiles_json()`. `conversion_plan::prepare(request, context)`
returns a move-only, in-process plan. Inspect `report_json()`, which includes
the full source catalog when supplied by the profile. Call
`apply(new_output_path, issue_ids, context)` with the confirmed decision IDs
or an empty list when no mapping choice is needed.
The result reports publication durability and any post-publication warnings.

For TX16W input the file facade accepts explicit FAT images or source folders
and an existing destination image template. Snapshots are bounded to 64 MiB
and 4096 files. For A-series input, a regular SFS image is read by range and
fingerprinted, not held as an image-sized snapshot. SFS input is bounded to
8 GiB in aggregate. The file facade rejects source folder symlinks,
nonregular entries, excessive depth and changed source membership. Publication
copies and fingerprints the destination, applies retained patches, and atomically
creates a new output. For a new-image profile leave both destination fields
empty; the file review's `newImage` describes the retained bytes. Both forms
publish only to a new path, never overwriting an existing file or input.
An accepted execution attempt consumes the plan even on failure or cancellation.

The CLI uses the same in-process file plan:

```bash
axklib convert --profile yamaha.tx16w-to-a-series \
  --source tx16w-files --destination template.hds \
  --selection '{"kind":"EXISTING_VOLUME","partitionIndex":0,"volumeName":"Samples"}' \
  --options '{"mode":"HIERARCHY"}' --output converted.hds
```

The command prints the prepared report and requests `APPLY` before publication.
If the report contains explicit mapping decisions, append their IDs as shown
in the prompt. Ordinary losses do not change the confirmation. Without `--output`, it
only prepares and prints the report. `--strict` disallows loss and uncertainty.
No serialized report can later be submitted as an executable plan.

On rate conversion, a terminal forward loop is resampled against its own periodic continuation so the loop tail does not ring against end-of-file silence. When a resampled terminal forward loop has a short source period (2 to 512 frames) whose integer output length would shift sustained pitch by at least 5 cents, the converter preserves sustained pitch within 1 cent by synthesizing the shortest bounded repetition (1 to 8 periods) preceded by an entry-preserving crossfade bridge, and updates the Wave Data and referencing Sample loop bounds together. If periodic reconstruction would exceed 16-bit headroom, the converter keeps the baseline resampled loop rather than clipping and reports a loss (`tx16w.loop_period_clipping` or `typhoon.loop-period-clipping`).

For a Yamaha OS instrument import, each Timbre's signed tuning moves its
Sample, not the shared Wave Data. Offsets outside -200..200 are omitted.
With its velocity curve switched off, Timbre Volume (0..99) sets Sample Level
and velocity sensitivity stays zero. Volume 0 is quiet, not mute; raw 0, 50,
72 and 99 map to Levels 8, 33, 61 and 127. For a legacy Voice bank with
Timbre Volume 75..99 and velocity segments (0,25,50) and (87,99,0), the
active curve sets Sample Velocity Sensitivity to 127, Low Limit to 18 and
Offset to -1. This is not a velocity gate: soft strikes still sound. A single
Sample does not reproduce the source curve exactly; soft and middle strikes
can differ by several dB. A separate legacy curve,
(0,50,50) and (87,99,0), can use Sensitivity 102, Low Limit 19 and Offset +4
at Timbre Volume 95 or 99. This preserves a soft strike as a sounding note;
the low limit is not a velocity zone boundary. This approximation applies
only to dry, narrow regions with both decay stages full and the supported
attack/release settings (99/99 or 30/37). The soft response may still differ
by about 4 dB. Other active curves are not replaced with static gain.

Unlooped Samples from legacy Voice banks use forward playback that responds
to note-off. For tracked Timbres without local amplitude modulation, Timbre
Release 30 through 64 maps monotonically to Sample AEG Release 40 through 78
(for example 30/32/35/37/40/42/48/56/64 map to 40/42/47/48/52/56/64/72/78).
These approximate note-off at the Wave root, not envelope key scaling across
the whole keyboard. Rates outside 30..64 keep the destination default.
For one slow envelope (Attack 30, both levels and decay rates 99, Release 37),
Best can write mode 0 Attack 37 and Release 48. It applies only to neutral,
unfaded legacy regions with the matching velocity and volume settings and
narrow key ranges. The attack is a modeled approximation. Lower and higher
notes can take different amounts of time to reach full level and to release;
the source's envelope key scaling is not transferred.
With both decay levels at full, Attack 32/48
approximates mode 0, Attack 40/56. The onset shape can still differ. With an
immediate attack, an isolated D1 or D2 fade to zero
at rate 32/40 maps to Decay 42/54 and Sustain 0. With immediate D1, equal
levels of 75/80/90/95 map to Sustain 32/48/80/112. These are approximations at
the original pitch, not the source envelope's key scaling. Other envelopes
retain destination defaults for the unmapped stages. Tracked version-0200 Voice
banks with the neutral playback extension (`7f ff 00 00 00 00 00 00`) use these
root-note attack, decay, sustain, and release approximations; the legacy-only
slow-attack (`30/37`) and release key-scaling rules do not apply to
version-0200 banks.

## Import a Typhoon sound disk

You can inspect the disks without converting them. Pass the members together.
On mixed disks, select the document with `formatId: "nuedge.typhoon"` for
Typhoon data; the Yamaha document has its own object identities.

```bash
axklib info --source-set keys-a.img keys-b.img
axklib convert --profile nuedge.typhoon-to-a-series \
  --source keys-a.img keys-b.img --destination template.hds \
  --selection '{"kind":"CREATE_VOLUME","partitionIndex":0,"volumeName":"Keys"}' \
  --options '{"mode":"HIERARCHY"}'
```

The example is a dry run. Append `--output imported.hds` to publish a new
copy after reviewing the plan. Use `EXISTING_VOLUME` to add to a named
volume instead. `WAVE_DATA_ONLY` transfers audio independently of instrument
dependencies. In `HIERARCHY`, a Performance becomes a Program, a Voice a
Sample Bank, and each playable split a Sample pointing to Wave Data. A
shared source Wave is stored once. A Voice selected on its own does not
acquire a fabricated Performance.

Review lists key and velocity ranges, Sample Level, Fixed Pitch, Sample Coarse and Fine Tune,
and the assigned Wave.
Group and split ranges are reported in MIDI notes: native keys 0 through
108 correspond to MIDI 12 through 120 before Performance transpose. Empty
splits stay silent, and the projection does not shift the Wave root.
Performance entry limits apply to the incoming key. Its semitone transpose
changes which split plays as well as the pitch of a normally tracked Sample.
The importer uses Program assignment key limits and Key Range Shift, so one
Performance can transpose a Voice without changing another. When a transposed
Voice mixes fixed and tracked Groups, separate Banks preserve the fixed pitch
without duplicating Samples or Wave Data.
Entry fine detune is applied per Bank assignment, separately from the Sample
fine tune. A source offset of -128 is rounded to -127 and reported in Review.
For an unlooped Wave, a Normal Group uses forward playback (`-->`), which
honors note-off; a One-shot Group uses `One ->`, which plays to the end.
A sustain loop is kept. A looped One-shot, Glide or Release trigger cannot
be fully reproduced; Best reports the approximation and Strict blocks it.
In particular, a Release Group is not triggered on key-up on the target.

Group Volume sets the Level of every Sample in that Group. Groups sharing
a Wave can therefore play it at different levels without altering its audio.
Raw Group values 0, 32, 64 and 96 map to Sample Levels 127, 64, 32 and 16,
respectively. The quietest setting (127) maps to Level 2, not mute. Review
flags the three settings where the closest available level is more than 1 dB
louder: raw 123 and 124 (Level 9) and raw 127 (Level 2).

A Performance entry adds attenuation to its Groups before the level is
rounded. The importer keeps the shared Samples at their own Group levels and
applies the difference on each Program's Bank assignments. Members that
need different offsets go into separate Banks, without making extra Samples
or copies of the Wave. For example, adding entry attenuation 1 changes a
full-level Group from Sample Level 127 to 122, but leaves a Group at raw
25 at Sample Level 71. Applying one fixed dB offset would miss that distinction.
Combined attenuation at or above 127 uses the same quietest Level 2.

Normally triggered, full-level Groups spanning all playable velocities, with
no additional active velocity or amplitude modulation, use these Sample controls:

| Group sensitivity / endpoint | Sample velocity sensitivity | Velocity low limit | Velocity offset |
|---|---:|---:|---:|
| 31 / 96 | +127 | 15 | +22 |
| 32 / 96 | +116 | 13 | +17 |
| 63 / 109 | +127 | 23 | -12 |

This preserves substantially more of the quiet-strike response without adding
Samples. The source changes level in steps; a single destination Sample does
not reproduce every step or its exact boundary. Review reports that loss.
For full-range Groups the same settings also apply at these raw Group
attenuations: 7, 8, 9, 25 and 50 for 31/96; 5, 6, 7, 8, 12, 14, 25 and 50
for 32/96. The Sample keeps its independently mapped Level. This improves
soft strikes; loud strikes can be slightly less accurate.
The low limit adjusts playing response, not the copied velocity gate. Narrower
full-level layers keep their original gate and use +80/0/0 for the otherwise eligible
31/96 and 32/96 responses.

Best mode uses nine exclusive velocity bands for the full-level 63/127
touch response on the supported single-entry centered routing in SFS volumes.
The bands share each original Wave. Only one Sample in a region can sound
for a given strike. If expansion cannot fit or the output is not SFS, the
single-Sample fallback +127/6/+3 keeps velocities 124–127 at full level,
but middle velocities can still differ by about 14.5 dB. The Voice must have
separate key regions, full velocity gates, bypassed filters and the matching
normal playback, envelope and modulation routing. Every selected Performance
using the Voice must have the same unattenuated, unshifted A01 entry and
output routing. Standalone Voices, shared layered entries and other routes
retain the default sensitivity. The approximation addresses gain, not
filter sound, pitch modulation or release timing. Review reports it as a
loss; Strict mode does not apply it.

Best mode also approximates Group touch 63/96 and 63/103 on dry, centered
single-entry Performances. All selected owners
of a Voice must use an unattenuated A01 entry across its normal key range,
with zero detune and a transpose of zero or +12. Its Groups must select
non-overlapping keys, cover all playable velocities, use normal tracking and
triggering, bypass filters and add no active velocity or amplitude modulation.
On SFS, ten or nine exclusive velocity bands share each original Wave, so
only one Sample per Group can sound for a given key and strike. If the Bank,
load or destination budget cannot admit expansion, or the output is floppy
or CD-ROM, a compact +127/14/-4 response uses one Sample per source region.
The compact response can differ by several dB at the loud end. Review
identifies the representation as an approximation; Strict does not use it.
Other response pairs and unsupported layouts retain the destination default.

A single active, non-frozen PBend-to-Pitch route on a Normal Group with a
positive whole range of 1, 2, 4 or 12 semitones sets the normal Sample bend
range. A second active bend route or an unknown row prevents this mapping.
The destination bend response between center and endpoints is not matched
exactly. Modulation-wheel vibrato is a separate mapping: for the supported
normal Group LFO and routing combination, the Sample uses a triangle LFO at
speed 74 with zero delay and zero initial pitch modulation. CC1 controls
pitch modulation depth at range +11, leaving the sound dry with the wheel
down. Review reports an approximation, not an exact match of phase, timing,
or wheel travel. Other LFO settings and routing combinations do not inherit it.

A normally triggered Group with a looped Wave can transfer its held
amplitude decay to each split's Sample. This applies to the raw Group
envelope L1=0 (full), L2=63 (minimum), At=127, D1=13 and Rl=45.
For this shape the Sample sustain is zero and the decay rate is:

| Typhoon D2 (raw) | 19 | 26 | 37 | 38 | 39 | 40 | 53 | 54 | 56 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| A-series Sample decay | 21 | 27 | 39 | 40 | 41 | 41 | 55 | 56 | 57 |

Review lists **AEG Decay Rate** and **AEG Sustain Level** on affected Samples.
For a second, two-stage looped shape (Normal, At=127, L1=25, L2=63, Rl=64,
no active amplitude modulation), the following D1/D2 pairs instead use one
decay to silence:

| Raw D1/D2 | 22/36, 22/38, 23/45, 23/51 | 24/38 | 26/38, 27/38, 28/127 | 31/127, 33/127 |
| --- | --- | --- | --- | --- |
| A-series Sample decay | 24 | 26 | 28 | 36 |

This approximation loses the transition between the two source stages.
Held notes can differ by several dB.

A different Normal, looped shape (L1=0, L2=63, At=127, D1=127, D2=37,
Rl=41) uses Sample decay 39, sustain 0 and release 42. This preserves the
fall while the key is held and the tail when it is released during that fall.
It requires understood modulation with no active amplitude or envelope route.
Other held rates and shapes keep the destination defaults; these tables are not
interpolated.

On normally triggered looped Groups with understood modulation and no active
amplitude or envelope route, raw Release 32 through 80 maps monotonically to
Sample AEG Release 33 through 77 (for example 32/40/45/50/56/64/72/80 map to
33/42/46/52/56/64/72/77). Normal Groups with unlooped Waves use the same
bounded table when Attack, D1 and D2 are all 127, both levels are full, and
there is no active or undecoded amplitude or envelope modulation. Playback
still ends when the Wave runs out. An unmapped release outside 32..80 (or on a
modulated Group) retains the Sample's default release and is identified in the
loss report. Raw Attack 24 with
both Group decay levels at full sets mode 0 and Sample AEG Attack 24.
A normal looped Group with both levels at full, D1=D2=127 and Rl=51
uses mode 0 and Release 52 at two additional attack settings: Group Attack 32
sets Sample Attack 32; Group Attack 58 sets Sample Attack 56. These pairs
require understood modulation with no active amplitude or envelope route.
The rise and tail are both approximations, especially when a short keypress interrupts the rise. Other
settings outside the listed combinations do not gain an attack or release mapping.

Group octave/semitone and fine settings tune each split's Sample, not the
shared Wave. A Group coarse setting of +12 raises playback one octave.
Both fine controls use 1,024 steps per octave: with neutral Wave tuning,
Group raw +32 becomes Sample Fine +32 (about +37.5 cents). When the Wave
has a pitch origin, its detune is subtracted from the Group fine setting.
The converter uses the available coarse and fine ranges together; a pitch
outside their combined range is clipped in Best and reported as a loss.

Fixed group scaling additionally turns on Fixed Pitch and adds the
difference between MIDI 60 and the Wave's Typhoon pitch origin.
For roots 48, 60 and 72 the correction is +12, 0 and -12 semitones.
Typhoon limits valid origins to MIDI 12 through 120. An absent AIFF
`INST` chunk or equal low/high notes means no origin and no correction.
The stored Wave root and audio are unchanged. Normal scaling leaves Fixed
Pitch off and adds no correction. Other scaling values fall back to normal
tracking with a loss in Best and block Strict conversion. Envelopes,
filters, modulation and Performance controls are not fully
translated. Best reports omissions; Strict blocks them. A Voice with an
explicitly empty Wave map is different from a missing Wave: Best can omit
the former, never substitute for the latter. Select an unaffected instrument
or supply the required disk and version before retrying.

Each planned Sample lists its **Source Group filter**: the native slot,
Axis, Dyn and Fix values. Slot 255 is bypass. Any other slot is an
assignment in the source filter bank, not a portable filter type. The
converter leaves the destination filter bypassed and reports one
`typhoon.filter-unmapped` loss per affected Voice, even when several of
its Samples use assigned filters.

## Create a TX16W Wave disk

First inspect the source and choose the Wave by its volume and occurrence,
not by its display name. Insert the returned IDs in the following commands:

```bash
axklib info --source-set source.hds
axklib info --source-set source.hds --document "$doc" --collection objects
options=$(jq -nc --arg doc "$doc" --arg wave "$wave" '{documentId:$doc,waveIds:[$wave]}')
axklib convert --profile yamaha.a-series-to-tx16w.wave-disk --source source.hds --options "$options"
axklib convert --profile yamaha.a-series-to-tx16w.wave-disk --source source.hds --options "$options" --output waves.img
axklib info --source-set waves.img
```

Use `SMPL` (Wave Data) IDs, not Sample or Sample Bank IDs. Selection order
assigns slots `.W01` through `.W64`, so two Waves with the same name remain
distinct. The base name is uppercased and shortened to eight ASCII characters;
unsupported characters become underscores. Review shows both names.

An unlooped forward or forward one-shot Wave maps to 33,333 Hz. A Wave-only
disk cannot store the distinction between gated and one-shot playback; for
a gated source, the review reports loss of note-off behavior. A forward loop
(`- -> O`) uses the nearer of 33,333 and 50,000 Hz, falling back to 33,333 Hz
if 50,000 Hz would exceed TX16W's 131,071-frame per-part limit. Because
A-series hardware never plays frames after a standard forward loop end, unplayed
post-loop tail frames are trimmed automatically and reported as a representation
note (`tx16w.post-loop-tail`). Loop-to-release Waves (`-> O ->`), where frames
after the loop end are played on key release, remain blocked because TX16W
cannot represent a post-loop release tail. When a looped Wave has an attack
shorter than 64 destination frames or a repeat shorter than 64 destination frames,
the converter unrolls whole loop cycles into the attack and/or repeat part
(`tx16w.loop-unroll`) so both parts fit within 64 through 131,071 frames while
preserving exact loop periodicity. A one-shot still uses two native
parts, without looping. Pitch metadata is reported as a loss: a Wave-only
disk does not store the source root key or fine tune. On conversion, signed
audio is rounded to the nearest 12-bit level (ties away from zero) and
saturated at the endpoints. Review reports rate changes, loop rounding and
precision loss. A STRICT plan with loss cannot execute.

File sizes include 512-byte padding; allocation uses 1,024-byte clusters.
For `wave-disk`, all selected Waves must fit one disk. For
`wave-disk-set`, the writer starts the next disk when the next whole Wave will
not fit. Selection order is preserved: for example, if the first two Waves
fit on `DISK01.IMG`, the third retains its `.W03` slot on `DISK02.IMG`.
Review identifies each Wave's disk. The 64-slot limit applies to the whole set,
not per disk. Neither route splits a Wave, writes instrument assignments, or
publishes a partial set when a Wave cannot be represented.

For an ordered set, use the same selection with a **new directory** as
the SDK or CLI output. Preparation alone creates nothing:

```bash
axklib convert --profile yamaha.a-series-to-tx16w.wave-disk-set --source source.hds --options "$options" --output disks
```

The file review lists the disk names, lengths and SHA-256 hashes in
`newImageSet.members`. Publication creates the directory atomically after
review, and refuses to replace even an empty directory.

## Axkdeck

From the TX16W Device view, choose **Convert**, browse the source server for
an existing writable A-series SFS image, then select the partition and volume.
The conversion adds objects to that volume; it does not replace the image with
a TX16W disk. This profile does not create a new image or format a physical
disk. The source workspace stays selected; the temporary destination session
is closed on clean completion or cancellation.

Dropping TX16W disks onto an open A-series destination uses the same review
policy. Select source occurrences and inspect the resulting objects and their
dependencies. Known changes such as resampling appear as conversion notes;
they do not require checkboxes. Changing inputs releases the obsolete plan
and clears mapping decisions. After a confirmed write, refresh failure offers
**Refresh**, never another write. An
uncertain submission offers **Check status** using the retained plan/job identity.
