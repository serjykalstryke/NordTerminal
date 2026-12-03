# Nord Terminal

**A native terminal emulator for the NordOS development environment.**

Nord Terminal is the graphical command-line interface
being developed for Nord Software.

It provides access to shell-based development and system
management workflows while preserving the architectural
boundaries of NordOS.

## Design direction

Nord Terminal should provide a responsive native interface
for developers and advanced users.

Its intended experience includes:

- Clear, readable terminal presentation.
- Configurable typography and appearance.
- Discoverable terminal controls.
- Integration with Nord development environments.
- Access to authorized subsystem sessions.
- Consistent Nord SoftGlass styling.

## Architecture

A terminal emulator provides an interface to an execution
environment; it is not itself the shell or subsystem.

Nord Terminal is intended to integrate with native
development tools and managed Nord Subsystems.

Terminal access must respect the authorization policies
of the selected execution environment.

## Development status

The current repository contains the inherited Cutefish
terminal implementation.

Its emulator core originates from Konsole through
qmltermwidget.

Migration to the native Nord Toolkit SDK, Nord execution
interfaces and SoftGlass remains future work.

The existing GPLv3 licensing obligations are retained.

## Existing implementation reference

The following documentation describes the inherited
implementation. Commands, executable names, screenshots,
dependencies and installation paths have not yet been
fully migrated to Nord identities.

Use an isolated development environment when testing
system integration or installation instructions.


A terminal emulator for Cutefish.

### Third Party Code

The emulator core comes from Konsole by way of
[qmltermwidget](https://github.com/Swordfish90/qmltermwidget).

## Dependencies

Terminal is built on [cutefish-toolkit](https://github.com/cutefishos/cutefish-toolkit);
install it first.

Debian/Ubuntu Dependencies:
```sh
sudo apt install cmake pkg-config libicu-dev libpcre2-dev libxkbcommon-dev
```

## Build and install
```sh
mkdir build
cd build
cmake -DCMAKE_INSTALL_PREFIX:PATH=/usr ..
make
sudo make install
```

## License

This project has been licensed by GPLv3.

## Related Nord projects

- [NordOS](https://github.com/serjykalstryke/NordOS)
- [Nord Toolkit](https://github.com/serjykalstryke/NordToolkit)
- [Nord Framework](https://github.com/serjykalstryke/NordFramework)

Original upstream history, copyright notices and
applicable licensing requirements are retained.
