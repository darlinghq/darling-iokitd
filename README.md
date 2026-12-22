# darling-iokitd

`iokitd` is the daemon behind `IOKit.framework` in [Darling](https://github.com/darlinghq/darling). On macOS the kernel answers IOKit's requests. In Darling, this user space program does: it serves IOKit's MIG calls and the power management ones, and publishes a registry of services based on the host's hardware, such as displays, input devices and disks.

launchd starts it from `org.darlinghq.iokitd.plist`, which registers the `org.darlinghq.iokitd` and `com.apple.PowerManagement.control` Mach services.

| Path | Contents |
|---|---|
| `src` | The daemon. `Host*` files talk to the Linux host, and `stubs.c` has routines that aren't implemented |
| `*.defs` | MIG interface definitions |
| `tests` | Host and guest tests |

## Building

This repository is built as part of Darling, where it's the `src/external/iokitd` submodule. It uses sources from Darling's IOKitUser, so it doesn't build on its own. The host needs X11 with XRandR, and libdbus-1. See the [build instructions](https://docs.darlinghq.org/build-instructions.html).

## Testing

There's no test target.

The host tests are Python scripts that build parts of `src` natively on Linux, without Darling:

```sh
python3 tests/host-display.py
```

`tests/host-*.py` and several other scripts work this way. Each one's docstring says how to run it, and some need `CC` or `CXX` set to clang.

The `.c` files in `tests` that don't start with `host-` run inside Darling. Build one for macOS against IOKit and CoreFoundation and run it with `darling shell`. Read its header comment first, because some need a fresh or disposable prefix.

## Contributing

See [Contributing](https://docs.darlinghq.org/contributing/index.html) for how to submit a pull request.
