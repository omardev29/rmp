# include/rmp/CLAUDE.md

These are the framework's public headers: what a game names. Two things to
read before changing one (Omar, 2026-12-17):

- **`src/rmp/CLAUDE.md`, first.** Several of the types declared here are read
  by optimised code that assumes things about them -- what is written there is
  not repeated here. The ones a header change reaches most easily:
  `rmp::detail::BehaviorOps` and `ops_for<B>()` (`object.h`), whose hooks the
  behavior walks keep a mask of; `Object::collision_layer`,
  `collision_mask` and `layer` (`object.h`), which the collision pass and the
  draw order filter and sort on; `rmp::behavior::Collectible`'s fields
  (`behavior.h`), which the magnets' reuse reads.
- **The repository's `CLAUDE.md`, for the rest:** any change to a file under
  `include/` -- a comment included -- is an API change, labelled `api-change`
  by the `api` job and waiting for Omar's `api-approved`; the simplicity rule,
  the naming table, and "our headers do not include each other".
