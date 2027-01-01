# TX16W Disk Import

Axklib can inspect Yamaha-native TX16W floppy images and project their sampler
data into a writable Yamaha A-series SFS volume. This is an import operation,
not a claim that TX16W objects are A-series objects or that a TX16W disk is an
A-series floppy.

## Inspect without importing

Use `info --source-set` when the paths are explicit members of one TX16W disk
set. This read-only operation needs neither a running server nor a destination.
Plain `info disk-a.img disk-b.img` still inspects two independent containers.

```sh
axklib info --source-set disk-a.img disk-b.img
axklib info --source-set disk-a.img disk-b.img --document tx16w-source-1 --collection objects --offset 0 --limit 100
```

Use the document ID from the first response. Select `relationships` to see
resolved, missing or ambiguous references. Each object's locations identify
the member, filesystem root, entry and record range. Select by ID rather than
by name: two disks may contain the same filename or identically named presets.
An incomplete set can be browsed; supply the missing disk explicitly to
inspect the combined set.

In the installed C++17 SDK, include `<axklib/sdk.hpp>` and
`<axklib/sdk/source_set.hpp>`, then call
`axk::source_set::open(paths, context)`. Its `summary_json()`,
`objects_json(documentId, offset, limit, context)` and
`relationships_json(documentId, offset, limit, context)` methods read the
catalog from that open. Limits are 1 to 1,024 records per page. Opening a set
checks its input files; paging the retained catalog does not read audio or
rediscover the disks. This file-client mode currently recognizes Yamaha-native
TX16W records on FAT images and A-series Wave Data on regular SFS images.
To go in the opposite direction, see [Create a TX16W Wave disk](conversion.md#create-a-tx16w-wave-disk).
This file-client mode does not search neighboring paths, open raw
devices or grant permission to write to the input.

Axkdeck accepts one or more `.ima` or `.img` TX16W disks through drag and drop.
The selected files form one logical disk set. When a writable SFS
volume is selected, that volume is the initial destination. When no volume is
selected, the import dialog requires a destination from the open hard-disk
image. FAT12 floppy, ISO9660, archive, and read-only sessions are not valid
destinations because the operation currently authors A-series objects only in
SFS volumes.

The dialog checks native references for missing companion data before preparing
the conversion. A complete explicit selection is authoritative. Otherwise, a
workspace FILE source can search its immediate containing directory on either
a local or remote server. A local desktop file can search authorized sibling
disk images when using the local server. The search starts with the selected
set's missing native files. A newly found Setup can name additional Waves; the
search follows those references in the same directory. Nearby names in natural
sort order are considered first, but a filename cannot establish membership.
Only nonconflicting suppliers needed by the selected set are **Auto-added**.
Use **Add disks** to choose an ambiguous or
missing companion explicitly. Browser files and desktop files uploaded to a
remote server require explicit selection of all members: they do not expose a
server-side source directory.

For an already-open disk set, **Search nearby images and retry** uses the same
matching rules. If multiple disks supply the named Wave, the open set stays
unchanged. Use **Add floppy image** to attach the known companion. Once the
set is complete, no nearby search is needed.

Source chips retain complete names in hover/focus help and have an adjacent
remove action. Removing a member prevents its automatic rediscovery until it
is explicitly added again. Adding or removing a member invalidates the reviewed
plan and consent immediately, then prepares the complete current set again.
Discovery failures remain visible with Retry; cancellation discards late results
and releases uploads owned by the canceled operation. A local desktop drop
reuses the seed upload from floppy inspection. Local path access stays within the
desktop's authorized per-file scope, not a recursive directory grant.

The server also provides the read-only
`POST /api/v1/companion-source-resolutions` job
(`images.companionSources.resolve`). It resolves selected FILE or UPLOAD sources
and returns actual members with their `SELECTED` or `AUTO_ADDED` origin and
remaining missing, ambiguous, unsupported or invalid requirements. A complete
explicit selection is authoritative and does not trigger discovery. Otherwise,
workspace FILE sources may search only the immediate parent of the first
selected file, including on remote servers. Discovery uses native references,
not numbered-filename guesses, and adds only uniquely matching suppliers.
Overlapping suppliers remain ambiguous rather than being selected by order.

Discovery is bounded to 1,024 directory entries, 4 MiB per source and 64 MiB of
candidate input, with at most 32 accepted members. It follows references, not
subdirectories or filesystem links. On a local desktop drop, sibling candidates
are inspected locally; only selected and accepted disks are uploaded. Limits
and cancellation fail explicitly. Exclusions suppress automatic
rediscovery; explicit re-addition takes precedence. UPLOAD references never
trigger a search of the server's staging directory. The dialog invokes this
resolution job automatically and reuses completed membership when only the
destination or fidelity changes.

The import uses the shared [directional conversion plan](conversion.md) contract.
Alternatively, open a TX16W document first and use **Convert** to select an
A-series destination image on the same server. Both paths prepare one immutable
plan and execute its reviewed output without repeating conversion.

## Import Stages

Inspection decodes TX16W Waves, Timbres, Voices, Performances, key regions,
assignments, native controls, and relationships. Destination planning then maps
that content to A-series Programs (`PROG`), Sample Banks (`SBAC`), Samples
(`SBNK`), and Wave Data (`SMPL`). An inspectable source is not necessarily
fully representable on the destination: review conversion notices before import.

## Supported Source Profile

The current profile recognizes Yamaha-native TX16W sets and their associated
Wave files in a FAT12 disk image:

| Source file | Decoded role |
| --- | --- |
| `*.Wnn` | Packed signed 12-bit PCM Wave, rate, attack length, repeat length, and loop mode |
| `*.Snn` | Setup table and Wave references |
| `*.Vnn` | Voice definitions and key regions |
| `*.Unn` | Performance definitions and Voice assignments |
| `*.Fnn` | Matching filter-bank entry zero is compared with the reference record for conversion review. Filter settings are not translated. |

A native set requires matching Setup and Voice files. Both the legacy Setup
layout and the `0200` layout are recognized. Independent native Setup groups
remain separate rather than being merged by shared Wave names. A Performance file is
optional; when it is absent, the adapter can create audition Programs for the
decoded Voices. Companion `P`, `O`, `C`, `R`, and `X` files are recognized as
auxiliary data but are not decoded by this profile. In particular, `.Cnn` Wave
payloads are not silently treated as absent `.Wnn` files. Compressed Wave data
is outside the current Yamaha-native profile and remains visibly unsupported
rather than being guessed.

A Voice may reference a populated Timbre whose native name is blank. The reader
keeps that record and its exact file-local slot; it does not create objects for
unused blank slots. A referenced legacy Voice with a blank name is recognized
as silent only when an unambiguous matching Setup and Voice bank show one
full-range split without a fade, a populated blank-name Timbre, and a
confirmed empty Wave slot. Other blank Voice references remain unresolved.
A fallback display label does not change the native name. Each Voice file
selects its own layout: legacy Voices address 64 Timbres and version-0200
Voices address 128.

With matching legacy Setup and Performance layouts, a trailing run of
allocation-group bytes `0xff` after valid groups is inactive. Its stored
Voice selectors do not create dependencies. Other layouts or a live slot
after the sentinel are not interpreted by this rule. The converted Program
still does not reproduce cyclic allocation or transposition between strikes.

The parser is bounded and rejects malformed headers and truncated logical data.
Wave decoding uses the attack-plus-repeat frame count declared by the TX16W
header; unused bytes at the end of a FAT allocation are not interpreted as PCM.
An odd final frame is decoded without inventing its unused packed partner.
Unknown native sample-rate markers use a visible 33,333 Hz default with a
verification notice rather than silently claiming an exact decode.

In hierarchy mode, **All sources in disk set** selects every Performance, or
every Voice in a group with no Performances. The planner follows their Voice
regions and Timbres to the required Waves. An unused Timbre remains browsable
with its missing reference, but cannot block an unrelated sound. A selected
Timbre that needs a missing named Wave blocks both Best and Strict. Adding its
companion can supply the named Wave. A confirmed empty Setup slot has no file
to find: Best omits just that Voice region and lists its name, native key
range and Wave slot under Review. Surviving regions keep their limits. If every
region of a selected sound is empty, Best names the omitted sound and imports
the others. An entirely empty selection writes nothing. Strict rejects these
omissions. Ambiguous, malformed or unsupported dependencies remain blockers.
If the set remains
incomplete, **Wave Data only** is an explicit recovery mode: it imports every
decodable `.Wnn` Wave from the selected members without inventing Programs,
Sample Banks, or Samples. Hierarchy mode imports only Waves reached by a valid
TX16W hierarchy; it does not retain otherwise unreferenced source Waves.

## A-Series Projection

The adapter uses the following hierarchy:

| TX16W source | A-series destination |
| --- | --- |
| Performance | Program (`PROG`) |
| Voice | Sample Bank (`SBAC`) |
| Voice region and referenced Timbre | Sample (`SBNK`) |
| Wave | Wave Data (`SMPL`) |

Program slots are allocated from the first available slots in the destination.
Names are normalized to the destination object limits and disambiguated against
existing objects. The preview shows the final slots, names, relationships, key
ranges, and target sample rates before the image is changed.

Import is one transactional alteration. A blocked mapping prevents the entire
operation, so a partial TX16W hierarchy is not left in the destination volume.

## Parameter Mapping

The preview classifies every non-trivial mapping:

- **Exact** means the source value has a direct supported destination value.
- **Representation** means an equivalent encoding changes, such as expanding
  signed 12-bit PCM to 16-bit PCM.
- **Loss** means resampling, approximation or an omitted source control.
- **Uncertainty** means an unverified interpretation or destination default.
- **Blocker** means the current writer profile cannot preserve the relationship
  safely, so import is disabled.

**Best** reports known changes, such as resampling a Wave, without requiring
acceptance. Only an explicit mapping decision needs confirmation. For example,
when a Voice has no Performance, review whether to create an audition Program
for it. Preparing a new plan clears the previous choices.

**Strict** rejects loss and uncertainty, while allowing exact and
representation-only changes. A blocker cannot be waived in either mode. If a
selected Performance has a broken dependency, exclude that Performance or
correct its source before converting the hierarchy. Review lists each broken
relationship once and identifies a selected sound that needs it when one is
known. To recover just the readable audio, choose **Wave Data only**; this
does not reconstruct missing Voice assignments.

Current parameter behavior is:

| TX16W parameter | A-series behavior |
| --- | --- |
| Packed 12-bit PCM | Decoded to signed PCM and authored as Wave Data |
| Native sample rate | Preserved when supported; otherwise resampled to the nearest supported A-series rate |
| Attack and repeat lengths | For a looped Wave, attack becomes the loop start and the remaining resampled frames become the loop length; when resampling a short terminal loop (2 to 512 source frames) would shift sustained pitch by at least 5 cents, the loop is expanded to 1 to 8 periods preceded by an entry bridge to keep pitch within 1 cent (see [Conversion](conversion.md)) |
| Loop mode | A native loop becomes an A-series forward loop; a non-looped Wave becomes one-shot playback with no loop window |
| Original pitch | Legacy files use the Timbre root; version-0200 files carry a separate original pitch per Voice region. Each Sample keeps its own root. Shared Wave Data keeps its first translated root and reports differing roots. Fine-pitched words that cannot be mapped to a whole note are reported and the region is omitted. |
| Version-0200 playback extension | `7f ff 00 00 00 00 00 00` preserves tracking, ordinary note-off and the supported root-note envelope and standard velocity-curve approximations. With timer and reserved bytes zero, signed fixed-pitch words from −6,144 through +6,144 set Fixed Pitch and add their pitch offset to valid Timbre tuning. Both use the region root and gated forward playback for unlooped Waves. Fixed-mode envelope and velocity approximations are not applied. Active timers and other unsupported extension records are reported; the special legacy-only and key-scaling mappings do not apply. |
| Version-0200 velocity-bias mode | An active curve with nonzero Timbre velocity-bias mode does not use a static velocity fit. Review reports the omitted response separately. Mode 1 can produce a velocity-dependent fade while the note is held, so sustained notes can be louder on import. An inactive curve still uses the ordinary fixed-Level mapping. |
| Voice region low/high keys | Packed split limits convert to inclusive MIDI notes 13 through 108. Omitted regions do not extend their neighbors. Out-of-range or invalid splits are reported, not clamped. |
| Timbre filter selection | The selected bank entry is checked, including when the selector is zero. A different entry or an ambiguous or unsupported matching bank produces a loss notice, not a guessed A-series setting. Banks match the Setup basename and numeric suffix within the selected set. An exact reference entry is recognized at slots 0–3 in a 1,536-byte bank and at slot 0 in a 2,048-byte bank. If no matching bank was supplied, selection zero adds no filter-specific notice; this does not establish that an absent bank sounds unfiltered. |
| Performance receive channel | Mapped to `=Smp` or a one-based A-channel (`A01` through `A16`) |
| Linked Performance slots | In a recognized single-group legacy Performance, slot 1 selects the instrument and the other 15 slots add polyphony. Their retained Voice number does not add a second Sample Bank. This applies to matching legacy banks with one uniform omni group, both main outputs, full Voice levels, no detune or active Performance modulation, and identical stored follower Voice numbers. The followers are untransposed; the leader can use the qualified static octave shift described below. A pair of eight-slot groups can map independently as described below. The converter does not recreate TX16W voice-stealing behavior. |
| Static Performance transpose | A qualifying legacy group with a single assignment and unshared Voice selector maps its transpose from -24 through +24 to the opposite signed Program Key Shift. The recognized single linked legacy shape preserves a leader-only -12 or +12 transpose with neutral followers, no individual outputs and the standard Performance control settings. The recognized `0200` one-group layout uses the explicit-channel leader and its 0 or +12 transpose; its neutral omni followers do not add another Bank. Incoming key limits reflect the source's post-transpose MIDI range (13 through 108). Sample roots and Wave Data are unchanged. Cycling and unqualified group transposes are reported, not authored. |
| Timbre Volume and active touch | A legacy region at Volume 99 with curve switch 1 and bytes `00 32 00 4b 63 00` (hex) can use Sample Level 127, Velocity Sensitivity 125, Low Limit 12 and Offset +20. The region must include its Wave root, have no fade or local LFO, have Timbre tuning from -31 to +9, and qualify for neutral filter and shared Voice routing. A second curve `19 41 04 5a 63 00` uses Sensitivity 109, Low Limit 5 and Offset +4 at Volumes 95 and 99 (Sample Levels 117 and 127); it also requires Attack 99 and Timbre tuning from -10 to 0. If the second curve's Voice has mixed owners, qualifying centered single-Voice Programs can share an alternate Bank with the calibrated Sample parameters and the original Wave Data. Review reports approximations, not identical response. Other volumes on these curves and unqualified regions retain the volume-loss notice. |
| Full-range Timbre touch | With switch 1, Volume 99 and bytes `00 32 32 63 63 00` (hex), Best mode can use exclusive velocity bands 1–52 and 53–127 that share the same Wave Data. The legacy Voice must have disjoint regions without fades and the matching reference filter at slot zero. The Timbre must have no local LFO, include its root, and have tuning from -20 to +20. Only centered single-Voice Programs receive the fit. If other Programs use that Voice, the fit goes in an alternate Bank while the original Bank is kept. If there is no room for the alternate Bank, the original is used. When every owner qualifies but the media or capacity cannot hold both bands, Best uses a single Sample with less accurate soft and middle strikes. Strict rejects these approximations. |
| Timbre Release | For tracked Timbres without local amplitude modulation, raw 30 through 64 maps monotonically to Sample AEG Release 40 through 78 (including 30/32/35/37/40/42/48/56/64 to 40/42/47/48/52/56/64/72/78). These approximate note-off at the Wave root; envelope timing across the keyboard is not reproduced. Rates outside 30..64 keep the destination default. |
| Timbre Release across a key range | For legacy rate 35, Best mode may add nonzero AEG key scaling when the entire region contains the root, stays within four semitones of it, and meets the neutral routing/envelope preconditions; otherwise it falls back to root Release 47. Rate 40 similarly adds key scaling in qualifying regions and falls back to root Release 52 otherwise. Neither rule splits Samples or changes PCM. |
| Slow attack interrupted by note-off | The supported legacy string Timbres with attack 30, release 37 and both held levels and decay rates at 99 use Sample Attack 37 (mode 0) and Release 48. This is limited to supported velocity/level and neutral routing combinations with narrow regions containing the Wave root. Selecting another Performance with a transposed or detuned assignment to the same Voice can disqualify that shared Sample. The further the played key is from the root, the more its tail can differ. |
| Performance LFO pitch modulation | Best mode approximates the legacy, zero-delay organ setting (raw speed/delay/wave/sync/AMD/PMD = 35/0/1/0/0/2) with a triangle Sample LFO at speed 72, pitch depth 4. This applies only to the supported header, original Voice region layout and neutral local Timbre modulation. A dry Program sharing the Voice keeps unmodulated Samples and the same Wave Data. Review flags the approximation: per-note phase and polyphonic behaviour need not match. Other nonzero PMD combinations are reported as omitted; Strict does not accept the approximation. |
| Voice Fade | Reported but not authored |
| Per-Voice volume, detune, output, and alternative group | In Best, matching legacy banks with two eight-slot groups on the same Voice can preserve separate left and right layers. This requires omni, full levels, neutral follower controls, and individual outputs disabled. A disabled left leader is not played. Leader detunes from -7 through +7 are approximated with Program Fine Tune Offset. For explicit left/right leaders with the supported stock controls, transpose pairs `(0, +12)`, `(0, -12)`, and `(+12, +12)` also preserve the octave and the shifted assignment's incoming key limits. Other nonzero shifts, detune values outside the supported range, and allocator behavior are reported as losses. Each layer has a separate Bank target but shares Wave Data. Other layouts and nondefault volume remain unsupported by this stereo mapping. |
| Centered Performance Volume | A legacy part with a unique group and Voice assignment, or the leader of one supported same-Voice legacy group, can approximate measured Performance Volume settings 75, 80, 84, 85, 88, and 90–98. This requires both main outputs with no individual routing, transpose, detune, or active Performance amplitude or pitch modulation. The Program Output 1 Level Offset changes the dry feed without rewriting the shared Sample Level. It does not apply to the stereo mapping above or to unmeasured settings. |
| Centered two-group Voice selection | In matching legacy banks with two consecutive eight-slot groups, slots 1 and 9 can select two different Banks without adding a follower's stored Voice as another layer. This requires Omni, both main outputs, no individual routing, detune or active Performance modulation, and uniform untransposed followers within each group. When both leaders have level 99 and the standard Performance controls, one leader can have +12 transpose while the other stays at zero. Only the shifted Bank gets Program Key Shift -12 and incoming keys 1..96. Other two-group transposes are not mapped by this rule. The source allocator and multi-group gain are not reproduced. |
| Destination-only Sample fields | Use the existing A-series writer defaults |

The A-series adapter preserves the TX16W Performance capacity of 16 Voice
assignments. A Voice referenced by several Performances is authored once as a
Sample Bank and shared by the resulting Programs. If the destination has no
free Program slot, the affected mapping is blocked. These constraints belong
to the A-series adapter, not to the neutral TX16W parser.

## Validation Workflow

From an open TX16W disk set, right-click **/** in Device view and choose
**Convert...**. Choose **Browse...** for the destination image, then select its
partition. Choose **Volume: Existing** to add the planned objects to a volume,
or **Volume: New** to create a named volume in that partition. The volume and
its objects are written together; canceling a preview creates nothing. Neither
choice replaces the image. This workflow
does not create a new image or format a physical disk.

Use the import dialog as a plan review:

1. Drop the selected `.ima` or `.img` files onto axkdeck. For a multi-floppy
   source, review automatically found companions or select known members
   together. Add missing or ambiguous members in the dialog.
2. Choose a partition on a writable SFS image, then an existing or new volume.
3. Choose **Programs and samples** for a complete hierarchy. Use **Wave Data
   only** deliberately when recovering decodable Waves from an incomplete or
   partly unsupported set.
4. Select the source occurrences to convert. Hierarchy selection includes
   required dependent objects; Wave Data only allows individual Waves.
   Review the planned names, slots, assignments, key ranges, rates and loops.
5. Choose Best or Strict and review the conversion notes. In Best mode,
   confirm only the specific mapping choices requested by the plan.
6. Import only when the retained plan reports that it is ready. Changes to inputs
   or destination require preparation again; expired or consumed plans cannot be
   executed. Use Refresh after a saved import whose cleanup or refresh failed,
   and Check status after an uncertain response. Never repeat an uncertain write.

For audible validation, compare the imported A-series Program layout with the
same TX16W disk in a known TX16W implementation. Check Program assignments,
key boundaries, root keys, pitch, loop points, and loop mode separately. An
audible match does not promote an omitted source control to an exact mapping.
