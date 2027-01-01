# src/rmp/CLAUDE.md -- the code that is fast because it is fragile

Read this before changing anything under `src/rmp/`. The
repository's `CLAUDE.md` is the map and the rules; this file is the list of
places where the framework is faster than the plain way of writing it, what
each one assumes, what breaks it, and the test that says so. Every place listed
here carries a `CRITICAL` or `WARNING` comment in the code that points back to
its section.

**The rule for all of them.** An optimisation here may change how much work is
done, never what a game sees: the same hooks called in the same order, the
same pairs, the same pixels. Each has a test that compares it against the plain
way (or holds the invariant it needs), and each test was seen red on a broken
copy before it was trusted. If a change makes one of those tests fail, the
change is wrong, not the test. If a change makes an invariant below false,
take the optimisation out in the same commit -- a slower framework is a bug
report; a framework that skips a hook is a game that breaks in silence.

**How it is measured.** `tools/perf_check.py` (`rmp ci perf GROUP`, CI's
`perf` job, eight runners) plays 25 cases against plain raylib and holds them
to `tools/perf_budget.txt`; `rmp test perf` reports what this machine does,
on its GPU when it has one, and holds nothing. A change here that moves a line moves it in the same
pull request, with the before and after in its description.

---

## The collision pass (`scene/collision.cpp`)

**`candidate_pairs()` filters before it orders.** A pair is pushed only when
`would_meet()` says detect() would act on it: `layers_interact()` and
`boxes_overlap()` of the swept boxes -- exactly the two checks `detect()`'s
loop starts with, in that order. Objects whose mask touches no layer in the
scene and whose layer no mask touches (`active`) are skipped before their
neighbours are read. With ten thousand objects at mask 0 the grid made and
sorted every pair that shared a cell, and `detect()` threw away every one:
4 200 instructions an object a frame.

- **Breaks it:** `detect()` doing anything with a pair before those two checks
  (counting it, reporting it, a callback); `would_meet()` reading anything but
  the two entries; the `active` test made stricter than "can meet anyone".
- **Holds it:** "the grid hands the pairs over in the loop's order" and
  "objects nobody can meet hand over no pair and change nothing"
  (`tests/collision_test.cpp`); the property "the grid hands the pairs over in
  the loop's order, layers and all" (`tests/property/collision_prop.cpp`); the
  existing "the grid and the O(n^2) loop agree". `use_grid = false` in
  `detect()` is the plain loop, unfiltered on purpose: it is the reference.

**`detect()` looks for no pair when no layer meets a mask.** The scene's
layers and masks ORed (`unions_of()`, read from the objects as they are at the
call, like `layers_interact()`): when they share no bit, no pair passes
`layers_interact()`, so the list is empty, `handed_over` is 0, and neither the
grid nor `candidate_pairs()` runs.

- **Breaks it:** a pair that interacts some other way than a mask touching a
  layer; reading the unions from anything but the objects' fields now.
- **Holds it:** "one mask that meets one layer is enough for a pair"
  (`tests/collision_test.cpp`), and every grid-against-loop test above.

**`order_pairs()` is a counting sort, not a comparison sort.** By the first
object, then each run by the second. The order is behaviour -- the
`_collision` callbacks run in it -- and it must be exactly
`std::ranges::sort` by `(a, b)`, which is unique only because no pair is
handed over twice (the corner-cell rule in `candidate_pairs()`).

- **Breaks it:** a pair handed over twice; a sort of the runs that is not by
  `b`; reusing `broad.firsts` or `broad.ordered` from inside a callback (they
  are the pass's scratch, like `broad.pairs`).
- **Holds it:** "the pairs come out in (a, b) order, exactly as a sort puts
  them" (`order_pairs_for_tests()`); and proved, for every list of up to three
  pairs, no index outside of `broad.firsts` or `broad.ordered` included
  (`rmp test prove collision`).

**A step is played through only when something in it is fast.** `Index::sweeps`
says whether any entry moved further than an overlap test can see
(`moved_fast`), or left its bounds on its way (`until`). When none did -- most
frames of most games -- `detect()` looks at where everything ended up and no
further: no `play()`, no contact put in order by time, nobody looked for among
the fallen in `collide()`. When one did, the contacts of the solids are taken in
the order they happen, each on the way what stopped it left, and every pair that
is not a stop is asked about afterwards, against those ways.

- **Breaks it:** a contact worked out from the way an object MEANT to go, past
  what stopped it (#132); one of the two held still while the other moves
  (#133); a slow one's box without the place it began in, which the pair is
  then never made for (#173); touching counted as inside, so that what is pushed against a wall goes
  through it, or the corners of a round shape's box counted as the shape (#143);
  work of `play()`'s done, or its scratch read, in a step where nothing sweeps; a
  stop applied to a pair that is not `solid` on both sides; the scratch of
  `this_step` used from a callback.
- **Holds it:** the "played through" cases of `tests/collision_test.cpp`, each on
  both axes, both ways and in both orders of spawning; the properties "a pair is
  told when its shapes met", against the distance between the two over the whole
  step, "a solid in a closed room is in it after any frames", and the two about
  the order of spawning (`tests/property/collision_prop.cpp`).

**One look for what the pointer is on, a frame.** `aim_pointer()` asks the scenes
the pointer reaches, the front one first, and stops at the first object; each
scene's `pointer()` tells only its own. Asked by each scene for itself, the last
one to look had the press (#149).

- **Breaks it:** a scene that runs without being in `scene_stack.reached`; a
  click or a drag told from anywhere but the turn of the object's own scene.
- **Holds it:** "one press is one object's, whichever scenes run"
  (`tests/input_event_test.cpp`).

## The index and its grid (`scene/collision.cpp`, `Index`, `built_grid()`)

The index is two things. The ENTRIES -- each object's shape, swept box and
where it came from -- are a snapshot taken at the first `index_for()` of a
world version, which is the top of the collision pass, and `rmp/object.h`
(the block above `RayQuery`) promises a ray exactly that: one fired after a
position was written by hand answers from the start of the pass. The GRID is a
function of the entries alone, so `built_grid()` builds it the first time
something walks it -- `candidate_pairs()`, when some pair can meet, or a
raycast -- and a scene whose layers meet no mask never builds it. The entries
are read from the scene's list in place (`scene_indices()`, `live_object()`),
never through a copy of it: nothing in that loop runs the game's code.

- **Breaks it:** building the ENTRIES lazily too (a ray would see moves made
  since the pass); building the grid from anything but the entries; anything
  that reads `broad.index.grid` without `built_grid()`; game code, a spawn or
  a destroy inside `index_for()`'s loop.
- **Holds it:** "a pass where nobody can meet still takes the picture the rays
  read" (`tests/collision_test.cpp`: a mutant that builds the entries at the
  ray goes red), "THE SECOND DIFFERENTIAL" and the property that the grid's
  ray is the loop's.

## Behavior walks (`behavior/behavior.cpp`)

**A walk whose hook no behavior has does not happen.** `Owner::hooks` holds
the hooks of the object's behaviors; `update_behaviors()`,
`late_update_behaviors()`, `draw_behaviors()` and `collide_behaviors()` return
at once when theirs is not in it. An Orbit has no `_collision`, so a dense scene's
110 000 touching pairs a frame walked both objects' lists for nothing.

- **THE INVARIANT:** `hooks` holds AT LEAST every hook of every attached,
  non-dead behavior. More is only slower; less is a hook silently never
  called. So it is ORed in by `attach()` (before `ready()`, which may start a
  walk), recomputed by `rehook()` after the list itself changed (an erase in
  `detach()`, `compact()`), zeroed only with the record (`owner_for()`,
  `release_behaviors()`, `reset_behaviors_for_tests()`), and never cleared bit
  by bit. Pausing (`enable<B>(false)`) leaves it alone.
- **Breaks it:** a new hook in `BehaviorOps` (`include/rmp/object.h`) without
  a bit in `hooks_of()` and an early return in its walk; a new way to add an
  entry to `Owner::list` that does not OR `hooks`; clearing a bit when one
  behavior goes while another with the same hook stays.
- **Holds it:** "a behavior's hooks are always in its object's mask", "a
  behavior added inside a walk is drawn the same frame", "a walk with no hook
  to call calls nothing and leaves nothing" (`tests/behavior_test.cpp`); the
  property "a skipped walk never skips a hook, whatever is attached, removed or
  paused" (`tests/property/behavior_prop.cpp`), which plays random attaches,
  removes, pauses and walks against a model and checks every call. `compact()`
  and `rehook()` are proved: whichever of three behaviors are dead and whatever
  hooks each has (`rmp test prove behavior_slots`).

**`compact()` runs only when a walk left a dead entry (`dirty`).** Dead entries
exist only between a `detach()` inside a walk and that walk's end.

- **Breaks it:** anything else that marks an entry `dead` without setting
  `dirty`: the entry stays forever, `behavior_count()` is still right (it skips
  dead ones), and Collectible's magnets, which read the list's size
  (`only_magnet()`), quietly stop reusing their candidates.

**An object with no behavior record is not walked at all.** `update()` and
`draw()` (`scene/object.cpp`) call `update_behaviors()`,
`late_update_behaviors()` and `draw_behaviors()` only when
`Storage::behavior_slot()` is not -1 -- which is what each walk's first lookup
answers with "nothing" anyway, at the price of a call. The slot is read at
each call, never once per object: the object's own `_update()` may give it its
first behavior, whose `_late_update` and `_draw` are that frame's.

- **Breaks it:** reading the slot once before the object's code; a record
  that exists with the slot at -1.
- **Holds it:** "a behavior an object gives itself runs its later hooks that
  frame" (`tests/behavior_test.cpp`).

**A walk keeps the record it started with while the object names the same
slot.** Each iteration used to look the record up again, because the user's
code may release the object's behaviors and the record may be recycled by
another object. Now it compares the slot and looks up only when it changed.
`owners()` is a `std::deque`, which never moves an element: the slot IS the
record.

- **Breaks it:** making `owners()` a container that moves its elements (a
  `std::vector`), which also breaks the pointer every walk keeps across the
  user's code.
- **Holds it:** "a record recycled inside its old object's walk ends that walk"
  (`tests/behavior_test.cpp`).

**What is taken off is kept until the frame ends** (`owner_pool.taken_off`), and
freed by `collect()`. A walk holds the behavior it is in, and a behavior called
by hand is held by nobody: a `Health` whose `on_damage` destroyed its object went
on in memory that was given back. What an object whose own memory goes had is
freed there and then (`free_behaviors()`): there may be no frame after it.

- **Breaks it:** freeing in `detach()`, in `release_behaviors()` or at the end of a
  walk; a path that ends a frame, or a run, without `collect()`.
- **Holds it:** "a behavior its own call takes off is there until the frame ends",
  under ASan, and "what is taken off is let go of when the frame ends"
  (`tests/behavior_test.cpp`).

**One of a kind, whoever adds it from inside an `_end`** (#137). The behavior
being added is in the list, `arriving`, before the one it replaces is ended, so an
`_end` that adds another finds the place taken; nobody is shown one that is
`arriving`. On an object that is gone, what is added is `inert`: it can be written
to, and gets no hook, `_ready()` and `_end()` included.

- **Breaks it:** ending the old one before the new one is in the list; a walk, a
  `get<B>()` or an `enable<B>()` that sees an `arriving` one; hooks ORed into the
  mask for an `inert` one.
- **Holds it:** "a behavior replaced by its own _end is one behavior" and "a
  behavior added to an object that is gone starts nothing"
  (`tests/behavior_test.cpp`).

## The draw order (`scene/object.cpp`, `draw_order()`)

The list is built in creation order and stable-sorted by `layer`; when no
layer is out of order it already is the sorted list, so the sort is skipped.
`draw()` TAKES the list out of the scratch for the pass and hands it back
after, where it used to copy it every frame: a `_draw()` that reaches
`draw_order()` refills a scratch that is no longer the pass's list.

- **Breaks it:** a second sort key, or building the list in another order --
  either way take the `is_sorted` check out with it; `draw()` walking the
  scratch itself instead of the list it took.
- **Holds it:** "the draw order is the stable sort by layer, frame after frame"
  and "a _draw that changes the world does not change the pass it is in"
  (`tests/object_test.cpp`).

## Who hears a key (`scene/object.cpp`, `input()`; `input/input.cpp`)

**A scene keeps a list of the objects that listen, and nobody else is asked.**
`spawn<T>()` works out when it compiles whether T has an `_input()` of its own
(`rmp::detail::HEARS_INPUT`, `rmp/object.h`) and hands it to `detail_spawn()`,
which puts the slot in `SceneObjects::listeners`. Ten thousand coins and one
player cost one call a key.

- **Breaks it:** an object that enters a scene by any other door than
  `spawn<T>()` with its real type (a factory that hands over a
  `std::unique_ptr<Object>`, say) has to say whether it listens, or it is deaf
  and nothing says so; a slot freed anywhere but `collect()` has to leave
  `listeners` as it leaves `indices`.
- **Held by:** "input: who listens", "an object may spawn, and destroy, from
  inside" and "front to back" (`input_event_test.cpp`).

**A frame in which nothing happened works nothing out.** `work_out_changes()`
compares the two samples and returns; `just_pressed()` reads the two samples,
as it always did, unless the list of changes hides an edge from them
(`changes.hidden`: a tap, a stick from one end to the other), and only then
walks the list.

- **Breaks it:** a new field of `DeviceState` that `_input()` should tell and
  the comparison does not read; a change recorded without `record()`, which is
  what sets `hidden`; changes handed out in another order than "what went down,
  then what came up", which is what makes the list agree with the two samples.
- **Held by:** "an event is a difference between two frames"
  (`property/input_prop.cpp`), which holds what `_input()` is told to what
  `just_pressed()` and `just_released()` say, over any devices.

## Collectible's magnets (`scene/object.cpp`, `behavior/behavior.cpp`)

Astra's (pull requests #102 and #104). Consecutive "plain" pickups -- an
`Object` of no subclass (`typeid`), `Edge::NONE`, not `solid`, whose only
behavior is a live, unpaused, uncollected `Collectible` with a magnet
(`plain_magnet()`, `only_magnet()`) -- reuse the list of collectors the first
of them found (`MagnetRun`, `nearest_offset()`), up to four masks and 32
collectors a mask; past that, the full scan.

- **The invariant:** between two plain pickups of one run, NO game code runs.
  `collision_layer` is a public field anyone may write, so a hook, a callback
  or a report sink between two pickups could change who collects, and the
  reused list would be wrong. The run ends (`run.clear()`) at every object
  that is not plain, at `bump_world_version()`, at the end of `update()`
  (`MagnetScope`), and when the count of reports changed (`can_reuse()`: a
  report sink is game code and may re-enter).
- **Breaks it:** a callback, a hook or a report added anywhere on the path from
  one pickup's `update_behaviors()` to the next's, unless it ends the run
  BEFORE it is entered; a new kind of object counted as plain; a new field
  `nearest_offset()` should read and does not.
- **Holds it:** the magnet tests of `tests/behaviors_more_test.cpp`, and the
  scene-walk counter (`RMP_TEST_SCENE_WALKS`, in the test build alone) that
  says how many full scans a frame made.

## Who was in an Area or hit already (`behavior/behaviors_world.cpp`, `HandleList`)

A list of handles that is asked "is this one in it?" for every contact of the frame: a
crowd of a thousand in one Area was a million comparisons. Past `FEW_HANDLES` the list
has places by the handle's own hash beside it; below, it is walked.

- **The invariant:** the places say where in the list each one is, so what changes the
  list keeps them (`add_to()`) or makes them again (`index_all()`), and the ORDER of the
  list is the order things are told in, which no hash decides.
- **Breaks it:** a `push_back` or an `erase` on the list by itself; walking the places
  to tell anything.
- **Holds it:** "together: a crowd in an Area costs what the crowd is"
  (`tests/interactions_test.cpp`), which counts the comparisons.

## Animator's tag (`behavior/behaviors_world.cpp`)

`Animator::_late_update()` assigns the chosen tag only when it changed
(`ours.chosen.assign()`): no string built a frame for every animated object.
Harmless unless `chosen` stops being the tag `play()` was given.

## Named resources and animation tags (`assets/resource.cpp`, `assets/animation.cpp`)

Astra's (#100). The table finds a resource by its name through an
`unordered_multimap` keyed by `std::string_view`s that BORROW the slots'
names; an Aseprite sheet is decoded once and its tags are indexed the same way.

- **The invariant:** what a slot holds never moves (a heap block of its own: the
  borrowed views point into it), and `let_go()` takes the name's entry out of the
  index BEFORE the name is released. A sheet's tag index lives exactly as long as
  the tags it borrows. A sprite keeps the tag it plays as a number, with
  `slot_serial()` of the sheet that number is of, and each payload has a serial no
  other has had (#153).
- **Breaks it:** storing the names inline in the slots; releasing or renaming one
  anywhere but through `let_go()`; keeping a tag index past its sheet.

## A menu asks for no memory (`ui/recycled.h`, `ui/look.cpp`, `text/text.cpp`)

The interface is described again in every frame, and its records -- a style's
layers, what a skin draws, the outlined texts -- were a list's nodes: ui/01_menu
asked for memory 11 times a frame and ui/04_settings 28. `Recycled` keeps their
places from one frame to the next, and a text's key and plural form are looked up
with no string or list made for it.

- **The invariant:** a frame of what stands still calls `operator new` zero times,
  and a record's address is good until `clear()` (Clay keeps it till the draw).
- **Breaks it:** a `std::string` made to look something up, a `std::vector` made to
  walk the languages, a record kept in a `std::list` or a `std::vector`.
- **Holds it:** `rmp ci perf` fails a case of `STILL` that allocates once;
  `tests/prove/recycled.cpp`.

## Handles are keys (`assets/slots.h`)

An `rmp::Handle` and an `rmp::Texture` hold a place and a generation, never an
address, and `Slots` is the one class that says whether a key still finds
anything: the object pool and the resource table are both one.

- **The invariant:** a key finds what it was made for, until that is dropped, and
  nothing ever after -- a place whose generation has run out is retired.
- **Breaks it:** keeping `&slots.at(i)` across anything that may take a slot;
  giving a place back before whoever walks it is done (`collect()` waits for the
  destructors); a second table with arithmetic of its own.
- **Holds it:** `tests/prove/slots.cpp`, for every order of the calls;
  `tests/property/object_prop.cpp` and `assets_prop.cpp`, against a model.

## The UI and the texts join the frame only when used (#105)

Not a speed but a size: the app's frame and the scene stack reach Clay, the
UI's fonts, the blur and `rmp::lang` only through `ui::detail::frame_hooks()`
and `rmp::detail::text_begin_frame()`/`text_end()`, which the UI fills when it
first starts, a notice is queued or a blur is asked for, and `rmp::lang` when
it is first used. A game with no menu is about 280 KB smaller.

- **The invariant:** each hook is called only where its work could not have
  happened before it was filled (a frame open, a notice queued, a blur asked),
  and the core never names a UI or text function directly.
- **Breaks it:** a direct call from `app/`, `scene/` or `input/` into the
  UI's heavy half; a default in `providers` that names the fonts or the measure.
  Nothing gates the size yet but the size budget's lines; the release of a
  one-scene game with no menu must not grow back to 1.18 MB.

## rmp::ecs (`ecs/ecs.cpp`, #119)

The pieces a game's own ECS uses. Not one optimisation of
the object model: a second way, and each piece is fast because of something
written down here.

**`Grid::query()` writes nothing.** The cells are built in `build()`, and a
query that crosses several cells a box sits in takes it in one of them alone,
the first its span and the area's share -- the corner rule the pairs follow --
never by a stamp in the grid. `rmp/ecs.h` promises any number of threads may
query one grid at once, and `examples/ecs/02_flecs` queries it from four.

- **Breaks it:** any write to `GridData` on the way through a query -- a stamp,
  a cache, cells built at the first query again; `query()` stopping being
  `const` on the data it reads.
- **Holds it:** "eight threads query one grid at once, and each gets the scan's
  answer" (`tests/ecs_test.cpp`), which the nightly ThreadSanitizer run plays:
  seen red under TSan on the stamped version (a data race at `++g.stamp`);
  "a box over many cells is found once by an area over many of them".

**The pairs are the plain loop's.** The grid is a copy of the collision
pass's (a cell the size of the average box, doubled to a budget, a counting
sort into the cells, a pair handed over once by the corner cell, a counting
sort into `(a, b)` order), not a call into it: that one is the objects', and
fragile in its own ways (above).

- **Breaks it:** a box placed in cells the loop would not pair (a negative
  size, a value that is not finite: `usable()` keeps both out of both); a pair
  handed over twice; the run sort not by `b`.
- **Holds it:** "the grid's pairs are the plain loop's, whatever the boxes" and
  the property "the grid is the O(n^2) loop", layers and all.

**The instanced sprite is `DrawTexturePro()`'s arithmetic, on the GPU.** The
vertex shader resolves the source, the flips, the size and the turn in the
same order as `DrawTexturePro()` (`rtextures.c`), and the two triangles are the
batch's (top left, bottom left, bottom right; top left, bottom right, top
right): counter-clockwise, which raylib's culling keeps, and the same
diagonal. They are six indices over four corners, so the shader runs four
times a sprite and not six. So an unrotated sprite is the same pixels, in a camera too; a
turned one takes the GPU's sine.

- **Breaks it:** another order of the arithmetic, another winding (culled:
  nothing drawn) or diagonal; a matrix that leaves out `rlGetMatrixTransform()`
  (an `rlPushMatrix()` lost); drawing without `rlDrawRenderBatchActive()`
  first (on top of what raylib drew later).
- **Holds it:** `ui_render_test`'s ecs checks -- instanced, one by one and by
  hand, pixel for pixel, plain, in cameras, under a pushed matrix -- seen red on
  ten planted mutants of the shader and the draw path (#119's description).

**`move_box()` is `move_through_map()` on a box.** The same steps, limit,
bisection and push-out as a solid object's (`scene/object.cpp`): a change to
one is a change to the other, or the two disagree. Where the push-out goes is one
function, `tilemap::detail::way_out()`: from the edge of one solid cell to the
next, so a corridor exactly as wide as the box is found from anywhere, where a
look at every pixel went past it (#147).

- **Holds it:** "move_box moves a box as one frame moves a solid object"
  (`tests/ecs_test.cpp`), over a lattice of starts and speeds; the property "the
  way out of what is solid is the shortest there is", against a look at every
  quarter of a pixel (`tests/property/tilemap_prop.cpp`).

---

## What IKOS proves (`bytes.h`'s `ByteReader`, and every file that says `// PROVED BY IKOS`)

Not fast, but as easy to break without noticing. `rmp test ikos` proves the functions a
file names in its `// PROVED BY IKOS` line, and `tests/prove/ikos.txt`, the list of all of them, never
gets shorter: a change that is right and that IKOS cannot follow is written another way. In the
image, `tools/dev_shell.sh ./rmp test ikos bytes` is one file's, in about a minute.

**`ByteReader`, which every file somebody may have made is read through -- an Aseprite sheet, a compiled
dialogue, the resource pack -- is proved for a file of any size and any number of reads**
(`tests/prove/ikos/bytes.cpp`), because all of it comes to one fact that IKOS keeps from one read
to the next: `at <= size`. `take()` keeps it, and is the only one that moves `_at` but `rest()`.

- **Breaks it for the reader's callers:** a parser with an index of its own into the bytes. A new file format
  is read through this class.
- **Breaks the proof, and is a mistake:** `_at + count > size` (it wraps); reading before `take()` said
  yes, or where it does not say (`_at` for `_at - 4`); `_at` moved by hand past what was asked.
- **Breaks the proof, and is not a mistake:** asking with `==` or `!=` (`if (_at == size)`), which says
  nothing of which side of it `_at` is on: with `>=` it is proved.
- **Does not break it**, each tried: the test of `take()` the other way round (`if (count <= size - _at)`),
  a byte read with a check of its own, two bytes as two reads of one.
- **Holds it:** the proof, the six changes above it that IKOS has to see, and the claim after it that shows
  that IKOS got to its end. ESBMC proves the same of twelve bytes, and what the numbers come to
  (`tests/prove/bytes.cpp`); `fuzz_aseprite` and `fuzz_rres` play whole files.

**The others are small**: a function that computes, most of them proved by ESBMC too, where IKOS adds
that the texts and lists they are given may be long. What stops it is an index that only another number
bounds, in a proof of `// IKOS intervals` (`polyhedra` keeps what two numbers are to each other), or
a function with no code in the proof.

---

## Before you push a change under src/rmp/

1. Read the section above for every file you touched.
2. `rmp test` (the unit tests and the properties above run there) and, in the
   pinned image, `./rmp ci tidy` and `rmp test coverage`.
3. `rmp ci perf GROUP` in the pinned image (`tools/dev_shell.sh`) for a
   change in a hot path -- the collision pass, the walks, `update()`,
   `draw()`, the assets -- and the new lines of `tools/perf_budget.txt` in
   the same pull request when they move; `rmp test perf` says what it does
   on this machine's GPU.
4. What your change takes for granted is an `RMP_INVARIANT` (`invariant.h`), not a comment.
5. `rmp test ikos NAME` in the image for a file that says `// PROVED BY IKOS`.
6. A new optimisation gets a section here, a `CRITICAL`/`WARNING` comment that
   names it, and a test that compares it with the plain way -- seen red on a
   copy that breaks it.
