# Contributing

Reports from other cars and firmware versions, and patches, are welcome.

## Reports

Say which car, which firmware, which iPhone and iOS version, what you did and what happened. Add the part of `CARPLAY.LOG` around the problem, after [reading it yourself](docs/troubleshooting.md#before-you-share-a-log).

**Never attach** the `CPAIR` folder, firmware files, or anything from an update disc.

## Changes

- Keep the [rules of the project](docs/architecture.md#rules-the-project-keeps). A change that writes to flash or patches stock code will not be accepted.
- A new write to a chip or to the front panel needs an explanation of **every byte**, and where the original software sends the same. "It seemed to work" is not enough. See [Safety](docs/safety.md#for-developers).
- Run `python tools/build.py` and `python test/run.py`. If you fix a bug, add the test that would have found it.
- Say what you tested in a car and what you did not.

## Style

Plain C, one topic per file, comments that say *why*. No allocation after the start. A task must never wait without a limit.
