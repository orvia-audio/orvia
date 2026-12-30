# Contributing

Write comments and commits in English. Keep each commit focused. Document units and failure conditions at public boundaries. Give keyboard and pointer input the same behavior and keep focus visible.

## Checks

Follow the [platform setup](docs/testing.md). Run these checks from the workspace root.

```sh
blood --frozen lint mix desktop engine orvia measure tooling
blood --frozen test mix desktop engine orvia tooling --release --engine native
```

Keep device callbacks bounded. Do model inference off the device thread and keep disk access on the control or recording side. For audio changes, run the transport and [listening checks](docs/testing.md#audio-routing-checks). Include block times for the affected workloads in your review.

## Dependencies

The compiler version in `workspace.blood` and the archive checksums in [tools/bootstrap.mjs](tools/bootstrap.mjs) must agree. Update package requirements in `package.blood`, run `blood pkg lock`, review `package.lock` and verify a fresh fetch. Check native header and library hashes and update [licenses](licenses) when changing those dependencies. A model update must include the new layout, reference tests, provenance and the hashes checked by [the distribution checks](tools/distribution.blood).

## UI snapshots

Use the [snapshot reviewer](https://orvia.s7a.dev/review/) to step through screens, pin comments and compare two commits. Review progress and comments stay in your browser. Copy or download the Markdown report to share feedback.

For a pull request, open the review link in its Linux CI summary, or choose **Compare → PR** and enter the PR head SHA. The viewer compares committed baselines from the merge base to the head, including fork PRs. If rendering differs from the committed baselines, the Linux check publishes the actual images in its difference artifact.

Ubuntu 24.04 CI renders each mixer screen in English and Japanese at 96 DPI. The fixtures use synthetic devices, a fixed waveform and a silent recording. Install the Linux dependencies from the desktop workflow and run the following check.

```sh
sh tests/ui/run.sh
```

A mismatch saves the actual image, the previous image and a highlighted diff under `target/ui-snapshots/`. CI uploads them as `ui-snapshot-differences`. For an intentional change, append `--update` and review the changed PNGs in [the baseline directory](tests/ui/snapshots). Add a fixture and a capture case when adding a screen.

Two Ubuntu hosts with Mesa 25.2.8 consistently produced slightly different rounding at blended edges. The [reviewed pairs](tests/ui/rounding.sha256) pin the SHA-256 of the baseline RGB bytes followed by the alternative RGB bytes and list the image path. An unrecognized one-level change still fails. Remove the corresponding line when replacing a PNG. Only add a new pair after inspecting the highlighted pixels and reproducing the same result on a second run.

## Build checks

Open a pull request for automatic Windows, macOS and Linux builds. Subsequent pushes to the pull request run the checks against its updated merge result. To check a branch before opening a pull request, run **Windows** and **macOS and Linux** from the Actions tab. Pushes to `main` and tags still run both workflows. Existing path filters apply to branch and pull request changes.

## Workflow dependencies

After editing an action reference, run `gh actions-lock` and commit the generated lockfile with the workflow. Run `gh actions-lock --verify` to check the pins.

## Versions

Use `X.Y.Z-snapshot.N` for distributed development builds and tag stable releases as `vX.Y.Z`. Set the version in the mixer and engine manifests and in `platform/state.blood`. Check that `target/orvia-tools version` reports the intended version. Increment `CFBundleVersion` in the macOS Info.plist for each distributed build. Within a Windows Installer series, snapshots use their sequence number as the third numeric field and stable uses 65535. Advance the series for the next release. Check a proposed mapping with `target/orvia-tools product-version VERSION [--series X.Y]` before editing the manifests.
