# Binary layout recovery notes

These are bounded observations from Xtensa disassembly. They are not yet a
drop-in parser specification; each field still needs confirmation against an
actual `/DigiADV/database/*.bin` file.

## Catalog/registry candidates

### `FUN_420317b8`

- reads a 16-bit value at record offset `0x42`;
- reads an 8-bit mode/status at `0x46` and accepts a small range after subtracting 2;
- obtains a table/object through `FUN_420127ec` using the 16-bit ID;
- reads a count at `0x6e` and an array base at `0x70`;
- compares 16-bit values in an 8-byte-stride array against the record value at `0x44`;
- calls `FUN_420156ec`/`FUN_420156ec`-adjacent helpers after a match.

This is consistent with a catalog entry containing an ID, a category/stage,
and an 8-byte-stride relationship list, but the field names remain provisional.

### `FUN_4203175c`

- calls `FUN_420315b4` to obtain/validate a source object;
- traverses a grid with row stride `0x60` and inner 16-bit elements;
- ignores zero IDs and dispatches each nonzero element through a callback at
  object offset `0x40`;
- passes a mode value `2` to the dispatch helper.

This is likely a compact skills/evolution relationship table rather than a
rendering routine. The conclusion is provisional until SD data is available.

## Arena operation envelope

`FUN_42030c00` allocates a small object, checks a byte flag, then writes or
validates fields labelled `schema`, `contract`, `owner`, `rules`, `path`,
`body`, and `post`. It also references the marker `ARENA_OPERATION_V1` and a
fixed hash-like contract string. The semantic wrapper is in
`digiadv_protocol.cpp`.

## Recovery flow

`FUN_42036e70` is a large orchestration function. Direct literal references
show Arena memory preparation, pet instance formatting, `/ready`, recovery
protection markers, and `PREVIEW_NO_AWARD`. It should be split into storage,
network, and state-transition functions in the final reconstruction; the
current protocol layer captures only the observable states.
