<h1>
  <img src="art/MintScan.png" width="48" alt="MintSCAN icon">
  MintSCAN
</h1>

![AmigaOS](https://img.shields.io/badge/AmigaOS-3.0%2B-orange)
![CPU](https://img.shields.io/badge/CPU-m68k-blue)
![Scanning](https://img.shields.io/badge/Scanning-eSCL%20%2F%20AirScan-0078D4)
![License](https://img.shields.io/badge/License-MIT-lightgrey)

**Modern network scanning for classic Amigas.**

MintSCAN is a standalone GadTools application which scans directly from an
eSCL/AirScan network scanner or multifunction printer to a file on your
Amiga. It is the scanning companion to
[MintPRINT](https://github.com/boingball/MintPRINT): no PC scan server,
vendor-specific Amiga driver, or system modification is required.

## Version 1.2.1

Version 1.2.1 makes PNG work with scanners that only produce JPEG and PDF, waits long enough for 600 DPI and A3 scans, and keeps Status and the newest messages in view. 1.2.0 follows scanners that redirect to HTTPS (Epson XP models that showed "error 301"), using AmiSSL 5 when installed. 1.1.1 improved scanner discovery display and tightened the status/output panel layout.

The previous 1.1.0 release added and hardened:

- Eight independent saved scanner profiles (Unit0 to Unit7).
- Live scanner state, manual IPv4/port Query, and an ASL save requester.
- Timeout-bounded connect, send and receive operations, including one retry
  for sleeping Wi-Fi scanners.
- DNS-SD SRV port and TXT `rs=` resource-root support.
- Complete HTTP framing and disk-write checks, with partial scans removed
  after truncation, timeout, malformed chunking, or write failure.
- Source-scoped DPI/colour validation and a model-specific workaround for the
  Brother MFC-J6930DW `BlackAndWhite1` firmware fault.
- A 400 DPI choice, Installer script, AmigaGuide, portable parser tests, CI,
  and guarded release packaging.

See [CHANGELOG.md](CHANGELOG.md) for the release history.

## Requirements

- Motorola 68000 or later.
- AmigaOS 3.0 or later.
- A TCP/IP stack providing `bsdsocket.library`.
- An eSCL/AirScan scanner reachable over plain HTTP.
- A 128 KiB stack (set in both the program and supplied Workbench icon).

Scanners that redirect plain-HTTP eSCL to HTTPS (some Epsons, which then
showed "error 301") are followed over HTTPS when AmiSSL 5 is installed; the
scanner's self-signed certificate is not verified. AmiSSL is only opened for
such a scanner. Discovering HTTPS-only `_uscans._tcp` services is not
supported yet.

## Quick start

1. Start the Amiga TCP/IP stack and run `MintScan`.
2. Click **Discover**. If mDNS cannot cross the network or emulator, enter an
   IPv4 address (optionally `:port`) and click **Query**.
3. Check the reported Model and Status.
4. Choose Source, Colour, DPI, Format, Size, and a destination.
5. Click **Scan**.
6. Click **Save Config** to retain the settings in the selected Unit.

Use `File > About MintSCAN...` for version and project details. `Help > MintSCAN Help...`
opens the AmigaGuide manual shipped beside the program.

The scanner creates the JPEG or PDF data and MintSCAN streams it unchanged to
disk. If PNG is chosen and the scanner cannot make it, MintSCAN converts the
scanner's JPEG on the Amiga (using zlib by Jean-loup Gailly and Mark Adler). A successful scan is only reported after the HTTP transfer and file
close have completed.

The full user guide is [docs/MintSCAN.guide](docs/MintSCAN.guide).

## Current scope

MintSCAN performs one-page flatbed or feeder scans. The selectors contain
fixed choices:

- Source: Flatbed or Feeder.
- Colour: Colour, Grayscale, or Black & White.
- DPI: 100, 150, 200, 300, 400, or 600.
- Format: JPEG, PNG, or PDF.
- Size: A4, Letter, Legal, or A3.

DPI and colour are checked against the selected source when the scanner
advertises discrete values. Source, format, and size are not yet dynamically
filtered. Multi-page ADF, duplex, HTTPS, IPv6/hostnames, and scan cancellation
are not implemented.

## Building and testing

A Bebbo-style `m68k-amigaos-gcc` toolchain is expected on `PATH`. Override
`CROSS` if the prefix differs.

```sh
make           # build MintScan
make check     # portable HTTP and DNS-SD parser tests
make release   # validate art and stage the Aminet bundle under release/
make clean
```

The release target validates the supplied Amiga DiskObjects before staging
them. It places `MintScan.info` beside the application, `MintSCAN.info`
beside the release drawer, and `Install.info` beside the Installer script.
The wrapper `GNUmakefile` then adjusts only the packaged drawer window
height, leaving the source icons untouched. See
[art/README.md](art/README.md) for the artwork manifest.

## Diagnostics and support

`windows_escl_probe.py` sends the equivalent eSCL requests from a PC on the
same network. It is useful for separating scanner firmware behaviour from an
Amiga networking or filesystem problem.

```sh
python windows_escl_probe.py SCANNER-IP --dpi 400 --color Grayscale8
```

Please [open an issue](https://github.com/boingball/MintSCAN/issues) with the
scanner make/model, AmigaOS version, TCP/IP stack, chosen options, and probe
output where possible.

Implementation notes are in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## License

[MIT](LICENSE) - Copyright (c) 2026 Darren Banfi (boingball).
