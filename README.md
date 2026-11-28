# A minimal IL2CPP mod for a Unity game on Apple Silicon

One C file, injected with `DYLD_INSERT_LIBRARIES`, talking to the game's own IL2CPP runtime.
No BepInEx, no external mod loader, no patching of the game binary on disk.

Written against *Punch The Walls* (Unity 6.x, IL2CPP, arm64 + x86_64), macOS 26/27.

> **Scope:** single-player, locally installed copy of a game you own. No DRM circumvention,
> no multiplayer advantage, no redistribution of game files.

---

## What it changes

| Value | Before | After |
| --- | --- | --- |
| Dynamite `basePrice` / `priceGrowth` | 850 | 0 |
| C4 `basePrice` / `priceGrowth` | 6000 | 0 |
| Shop stock `V3State.stockC4` / `stockDyn` | 5 / 3 | 999, kept full |
| Max owned `ShopItem.maxCount` | 5 / 6 | 999 |
| `Progress.StockMax()` (UI label) | 5 / 3 | 999 *if* the stub lands (x86_64 only) |

Values are written to live objects, then re-applied on a timer, so purchases do not deplete stock.

## How it works

1. **Load.** A wrapper script replaces the bundle's main executable, exports
   `DYLD_INSERT_LIBRARIES=.../ptw_mod.dylib`, and `exec`s the real binary (kept as
   `Punch The Walls.orig`). The bundle is then ad-hoc re-signed, otherwise the kernel refuses to
   execute it.
2. **Resolve.** A `__attribute__((constructor))` runs at load time and resolves every `il2cpp_*`
   entry point with `dlsym(RTLD_DEFAULT, ...)`. Nothing is linked at build time.
3. **Find.** Enumerate the domain's assemblies, pick the game image by name, walk to
   `ShopItem`, `V3State`, `Progress`.
4. **Patch.** Read the current value with `il2cpp_field_get_value` /
   `il2cpp_field_static_set_value`, log old → new, write the new value. Field offsets come from
   the runtime, so a game update that reorders fields does not break the mod.
5. **Verify.** Every write is logged, and a verification pass calls the game's own
   `Price()` / `StockMax()` accessors afterwards to confirm the values the game itself reads.

## The interesting part: why the method stub usually fails on arm64

The UI reads its "stock max" label from `Progress.StockMax()`, so patching the backing field alone
leaves the display wrong. The honest way to fix that is to replace the method body with
`return 999`.

The mod attempts exactly that, and logs what happens. On an arm64 native process the attempt fails,
and the failure is informative rather than mysterious:

- `mprotect(page, ..., PROT_READ|PROT_WRITE|PROT_EXEC)` on a page of a signed image returns an
  error, because the page already has `max_protection` without write.
- Falling back to `mach_vm_protect(..., VM_PROT_COPY)` gets a private copy — but the *executable*
  copy is what the CPU will fetch, so writing to the COW copy does not change the code that runs.
- Under Rosetta as x86_64 the same code path succeeds, because the translated code lives in
  writable memory the process owns.

So on arm64 the mod ends up **data-only**, which is exactly the tradeoff it was written around. The
log line says so plainly instead of pretending the patch worked:

```
[ptw_mod] note: StockMax() 显示上限无法改写（游戏二进制受签名保护），库存值本身已拉满
```

That single decision — patch data, never rely on patching code — is what makes the mod survive
game updates and work on both architectures.

## Layout

```
src/ptw_mod.c        the whole mod (≈360 lines, no dependencies)
ptw_mod.cfg          maxStock=999, patchStockMax=1
install.sh           install / repair: wrapper + backup + re-sign
entitlements.plist   entitlements used when re-signing the bundle
```

## Install

```bash
bash "PunchMods/install.sh"
```

Re-run it after any game update or Steam file verification — both restore the original executable.

## Config

```ini
maxStock=999        # shop stock and owned cap
patchStockMax=1     # try to rewrite the UI label too (arm64 will skip)
```

## Uninstall

```bash
# disable only
mv PunchMods/ptw_mod.dylib PunchMods/ptw_mod.dylib.off

# full restore
rm "Punch The Walls.app/Contents/MacOS/Punch The Walls"
mv "Punch The Walls.app/Contents/MacOS/Punch The Walls.orig" \
   "Punch The Walls.app/Contents/MacOS/Punch The Walls"
```

## What this taught me

- `arch -x86_64 ./binary` silently drops `DYLD_*` variables — inject without `arch`, or the dylib
  never loads and nothing tells you why.
- Editing anything inside a `.app` invalidates its signature; dump the original entitlements
  *before* your first edit.
- On arm64 you cannot count on writing executable pages. Design around it from the start.
- Logging old and new values on every write turns "the game is broken now" into
  "the write at line 240 did it".

---

中文说明见 [README.zh-CN.md](README.zh-CN.md)。
