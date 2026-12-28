# include/rmp/CLAUDE.md

These are the framework's public headers: what a game names. Two things to
read before changing one:

- **`src/rmp/CLAUDE.md`, first.** Several of the types declared here are read
  by optimised code that assumes things about them -- what is written there is
  not repeated here. The ones a header change reaches most easily:
  `rmp::detail::BehaviorOps` and `ops_for<B>()` (`object.h`), whose hooks the
  behavior walks keep a mask of; `Object::collision_layer`,
  `collision_mask` and `layer` (`object.h`), which the collision pass and the
  draw order filter and sort on; `rmp::behavior::Collectible`'s fields
  (`behavior.h`), which the magnets' reuse reads.
- **The repository's `CLAUDE.md`, for the rest:** the API may be extended, and is
  changed only for a very good reason, with every change listed in the pull request
  ("A pull request says first what it does to the API"; `rmp test api-update` writes
  the list, `tools/public_api.txt`); the simplicity rule,
  the naming table, and "our headers do not include each other".
