# Install S7 0.3.0

Use this guide with 0.3.0 packages. While 0.3.0 is in verification, the
[S7 releases page](https://github.com/alukin/s7/releases) still offers 0.2.0
as the latest published version. For those downloads, see the
[0.2.0 release notes](RELEASE_0.2.0_NOTES.md#artifacts).

## Choose a download

| System | Package | Features |
| --- | --- | --- |
| Fedora 45 x86-64 | Fedora RPMs | Studio, headless runtime, sound, SDR, FFmpeg and GStreamer adapters |
| Ubuntu 26.04 LTS amd64 | Ubuntu DEBs | Studio, headless runtime, sound, SDR, FFmpeg and GStreamer adapters |
| Linux x86-64 with a compatible system runtime | `s7studio-0.3.0-linux-x86_64.tar.gz` | Portable Studio and runtime with sound and SDR |
| Windows 10 or later, x86-64 | `s7studio-0.3.0-windows-x86_64.zip` | Portable Studio and runtime with PortAudio sound |

Use the RPMs or DEBs on their matching distribution to let the package
manager resolve system dependencies. The portable archives are ready to
extract and run. Their Qt and runtime bundles are assembled at build time.

## Fedora and Ubuntu

Download `s7` and `s7-studio` of the same version and packaging revision
into one directory. For a headless installation, download only `s7`. The
development package (`s7-devel` on Fedora or `s7-dev` on Ubuntu) is optional
and provides the SDK for building plugins and hardware providers.

From the download directory, use the command for your distribution to install
Studio and the runtime.

```sh
# Fedora 45
sudo dnf install ./s7-0.3.0-*.rpm ./s7-studio-0.3.0-*.rpm

# Ubuntu 26.04 LTS
sudo apt install ./s7_0.3.0-*.deb ./s7-studio_0.3.0-*.deb
```

For a headless installation, omit the `s7-studio` file from the command. To
add the SDK, include the matching `s7-devel` or `s7-dev` file. The same
installation commands replace the former `s7-libs`, `s7-runtime`,
`s7-hardware`, and `s7-analysis` packages when upgrading from 0.2.0.

`s7` recommends the FFmpeg and GStreamer runtime libraries. The native
package guide covers [installing without those recommendations](NATIVE_LINUX_PACKAGES.md#install-and-check).
For GStreamer audio in Studio, follow the
[provider setup instructions](../s7gstreamer/README.md#audio-saved-diagrams-with-backend-gstreamer).
For whole-frame video, use [the `s7gst-video` command](../s7gstreamer/README.md#video-s7gst-video).

Launch **S7 Studio** from the application menu or run `s7studio`. Run
`s7studio --version` to check the installed version or `s7runtime --help`
to check a headless installation.

## Portable Linux tarball

Extract the archive into a directory you own and run Studio from there.

```sh
tar -xzf s7studio-0.3.0-linux-x86_64.tar.gz
cd s7studio-0.3.0-linux-x86_64
./s7studio --version
./s7studio
```

The archive bundles Qt and S7's plugins. It relies on the host for a
compatible glibc and C++ runtime, desktop graphics and sound libraries. If
launch fails with a missing library or a `GLIBC` or `GLIBCXX` version error,
check the release artifact's requirements against your system. See the
[Linux packaging notes](../tools/linux/NOTES.md) for the host library list
and tested baselines.

## Portable Windows ZIP

Extract the entire ZIP with **Extract All**, then open `s7studio.exe` in the
extracted folder. Keep the DLLs, plugins, and QML directories with the
executable. The ZIP includes the required application runtime DLLs. To
check the version, run this command in PowerShell from the extracted folder.

```powershell
.\s7studio.exe --version
```

## Run a first diagram

In Studio, open **File → Open Labs…** and select **FN01 — One sample of
memory**. Open its diagram and select **Run**. The [Studio user guide](STUDIO_USER_GUIDE.md#first-simulation)
explains how to inspect the result and change the run settings.
