# PyRogue drivers that override `readBlocks()`

Surveyed 2026-12-14 for [Rogue PR #1635](https://github.com/slaclab/rogue/pull/1635).

**Keep direct polling as the default for all 12 existing overrides.** One driver already forwards selected reads correctly. Eight need a different read path if polling is to acquire a coherent hardware snapshot. The other three implement bulk or tree-wide operations that do not belong in a polling cycle.

There are two independent decisions for each driver.

- **Support explicit selections** so `readBlocks(blocks=...)` reads just the requested local Blocks, including bulk-excluded ones. An empty selection does no I/O. Passing both `variable` and `blocks` raises `ValueError`.
- **Opt into polling** with `@pr.pollWithReadBlocks` only when scheduled reads need that driver's acquisition sequence. PollQueue passes only Blocks owned by that instance, with `recurse=False`. It waits for those Blocks. The driver must complete extra work itself. A slow sequence delays all other polls.

## Recommended changes

| Repository | Driver and source | Recommendation |
|---|---|---|
| surf | [`Si570`](https://github.com/slaclab/surf/blob/6b787eea6a52ae4f9ff381e7a6562f1e9fc9dffc/python/surf/devices/silabs/_Si570.py#L574-L579) | **Fix selection handling first.** The first call to the base class forwards `blocks` correctly. The `variable is None` branch then forwards both `blocks` and `variable` when adding registers 7–12, which raises `ValueError` after the selected reads may have started. Add those registers only when both arguments are `None`. Keep direct polling. |
| surf | [`Ad9249ReadoutGroup`](https://github.com/slaclab/surf/blob/6b787eea6a52ae4f9ff381e7a6562f1e9fc9dffc/python/surf/devices/analog_devices/_Ad9249Legacy.py#L147-L170) | **First candidate for coherent debug polls.** The existing bulk path freezes the whole debug bank and reads all bulk-enabled Blocks. Handle selections explicitly. Only freeze for `AdcChannel` data, never for a status-only poll. Enable the hook if users need simultaneous channel samples. |
| coulter | [`ELine100Config`](https://github.com/slaclab/coulter/blob/846bf12ec60bfda6cdf992340ecf83b5cc910b16/software/Coulter/python/coulter/_coulter.py#L305-L306) | **Conditional candidate.** The [read helper](https://github.com/slaclab/coulter/blob/846bf12ec60bfda6cdf992340ecf83b5cc910b16/software/Coulter/python/coulter/_coulter.py#L287-L302) issues `ReadAsic` before reading the register image. If fresh ASIC configuration polls are needed, port the legacy transactions, distinguish the direct `EnaAnalogMonitor` Block from shifted configuration, and run one readback per selected configuration batch. Confirm that periodic readback is appropriate before opting in. |
| warm-tdm | [`RowModuleDacs`](https://github.com/slaclab/warm-tdm/blob/8920f6b99c5825db5dab71546d91c00b96e40c3b/firmware/python/warm_tdm/_RowModuleDacs.py#L14-L36) | **Keep the parent out of polling.** The override waits on its parent and serializes child reads. [The polled status register](https://github.com/slaclab/warm-tdm/blob/8920f6b99c5825db5dab71546d91c00b96e40c3b/firmware/python/warm_tdm/_Ad9106.py#L157-L165) belongs to `Ad9106`. A parent hook cannot sequence child polls. Delegate local selections before the parent wait. Investigate any bus serialization requirement at the child or shared transport. |
| ldmx-firmware | [`Apv25`](https://github.com/slaclab/ldmx-firmware/blob/250bb0967ec2f6ebae8bf43118276b57fae954d1/firmware/common/tracker/python/ldmx_tracker/_Apv25.py#L360-L362) | **No change needed.** The override forwards all keywords to the base class. [Two error flags](https://github.com/slaclab/ldmx-firmware/blob/250bb0967ec2f6ebae8bf43118276b57fae954d1/firmware/common/tracker/python/ldmx_tracker/_Apv25.py#L67-L91) already share a register and poll every ten seconds. Direct polling reads that Block once. The redundant override could be removed. |
| switchtest | [`GenericMemory`](https://github.com/slaclab/switchtest/blob/765336bf16da5875b36f9769539e9ff9df667af3/switchTest.python/python/surf/misc/_GenericMemory.py#L95-L115) | **Defer until a port.** Each call drains the entire root and uses legacy blocking transactions. Confirm why serialization is needed before implementing local selections. Avoid a root-wide wait in the polling thread. |

## Additional ADC implementations

These six overrides follow the same debug-freeze pattern as SURF's legacy AD9249. They would expand a selected read into a bulk operation or reject the new argument. Prefer sharing the SURF solution where the register maps agree. Port independent copies only if still deployed.

| Repository | Driver and source | Current behavior |
|---|---|---|
| SurfAES | [`Ad9249ReadoutGroup`](https://github.com/slaclab/SurfAES/blob/dd21662719cee7f8bd85c67463e654223f448c2d/python/surf/devices/analog_devices/_Ad9249.py#L420-L443) | Accepts extra keywords but chooses the bulk path for a selection. |
| SurfAES | [`Ad9249ReadoutGroup2`](https://github.com/slaclab/SurfAES/blob/dd21662719cee7f8bd85c67463e654223f448c2d/python/surf/devices/analog_devices/_Ad9249.py#L578-L596) | Same bulk behavior, with its own channel layout. |
| SurfAES | [`Ad9681ReadoutManual`](https://github.com/slaclab/SurfAES/blob/dd21662719cee7f8bd85c67463e654223f448c2d/python/surf/devices/analog_devices/_Ad9681.py#L526-L549) | Freezes the bank on bulk reads. Individual reads bypass the freeze. |
| SurfAES | [`Ad9681Readout`](https://github.com/slaclab/SurfAES/blob/dd21662719cee7f8bd85c67463e654223f448c2d/python/surf/devices/analog_devices/_Ad9681.py#L711-L729) | Also freezes on bulk reads and bypasses the freeze on individual reads. |
| amc-carrier-init | [`Ad9249ReadoutGroup`](https://github.com/slaclab/amc-carrier-init/blob/a2bf6ac761ce68794209f2a6deb97da5ced89c5e/software/common/python/surf/devices/analog_devices/_Ad9249.py#L388-L407) | Fixed signature and older Block API. Requires a port before selected reads. |
| switchtest | [`Ad9249ReadoutGroup`](https://github.com/slaclab/switchtest/blob/765336bf16da5875b36f9769539e9ff9df667af3/switchTest.python/python/surf/devices/analog_devices/_ad9249.py#L322-L334) | Fixed signature and legacy background transactions. Requires a port before selected reads. |

For an ADC port, validate the transaction sequence with emulated memory. A status-only poll should read one Block and issue zero writes. A multi-channel snapshot should freeze once, read only selected Blocks, finish those reads before releasing the freeze, and release it in `finally` on failure. Test a mixed status/channel batch, an empty selection, and an unselected channel. Preserve explicit bulk-read behavior.

## Related work outside the default-branch count

The SURF and Warm TDM `pre-release` versions of the three overrides listed above matched their default-branch versions when checked. Two additional SURF drivers on `pre-release` are especially good fits. Neither defines `readBlocks()` there yet.

- [Pac1954](https://github.com/slaclab/surf/blob/pre-release/python/surf/devices/microchip/_Pac1954.py#L1218-L1236) refreshes the latched measurements, waits for the new snapshot, and reads the associated control and range settings. Share one refresh across selected measurements. Avoid refreshing for configuration-only polls.
- [Tmp451](https://github.com/slaclab/surf/blob/pre-release/python/surf/devices/ti/_Tmp451.py#L551-L558) reads configuration and the high and fractional temperature bytes under one lock. Preserve the byte order for each requested temperature.

The local Warm TDM checkout already has companion changes for both sensors in its SURF submodule. Its `_MonitorGroup` delegates explicit reads to the source drivers. Keep polling on those source drivers so the view does not duplicate acquisition. These local edits are separate from the GitHub inventory.

## Coverage and limitations

GitHub code search returned 131 Python files mentioning `readBlocks` across 43 repositories, including a separate fork search. Cross-checked the search excerpts against exact definition searches, fetched the candidate sources and parsed the Python syntax trees. The 12 executable driver overrides span 10 files in 7 repositories. Eight accept `**kwargs`, four have fixed signatures, and none explicitly names `blocks`. Only `Apv25` transparently forwards a selection to the new base implementation.

Excluded the base Device and module helper in Rogue and rogue-docker-test, documentation, call sites, and commented-out definitions in Warm TDM, ldmx-firmware, heavy-photon-daq and lsst-pwr-ctrl-core. Counts cover indexed default branches visible to the connected accounts. Unindexed files, other branches, dynamically installed methods and deployment-specific polling settings may differ. This was a source review without hardware validation.
