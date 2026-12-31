# Pluto Nano direct USB radio

Connect the Pluto's **data** port to the computer or Android USB host with a data cable. Power the radio according to its own documentation. If the host cannot supply the radio, use a suitable powered hub. Wait for the radio to finish booting.

Open **SDR → Pluto → RX** and press **Connect**. With a board that lacks a C5 the receiver opens directly. No Recon link is needed. The built-in Recon receiver remains a separate choice.

- Android 9 or later requires USB host capability. Accept the permission dialog for your radio.
- macOS requires libusb 1.0. The app checks the app bundle and the standard Homebrew locations. Install with `brew install libusb` if missing.
- Linux needs libusb-1.0.so.0 and permission to access the USB device. Install the distribution's libusb 1.0 runtime and Pluto device access rules. Avoid running the app as root.

Enter a center frequency in MHz and confirm, tap the plot, or drag the trace or waterfall horizontally to retune. The book icon opens a searchable list of common uses. The labels are references, not signal identifications. ADS-B locks tuning to 1090 MHz. The plus and minus buttons shift by one quarter of the selected rate. The display uses the actual returned center and sample rate. The radio sets the range, gain and bandwidth limits. Peak hold, freeze, the waterfall, and FFT sizes 256 to 2048 run locally. Press Disconnect to release the IIO interface. Freeze holds the picture while the receiver continues. Leaving the spectrum closes the receiver. ADS-B can stay active for map use.

The driver expects the ADALM-Pluto USB identity 0456:b673 and the USB IIO interface with paired bulk endpoints. Network-only firmware, DFU mode and other USB identities are not handled. It reuses the project's pluto_core.h. Build from the repository with the firmware directory alongside app.

Host transport check on macOS or Linux: `bash native/pluto_usb/test/check.sh` from app. This links a simulated USB device in a temporary directory. The fixture checks actual request types, endpoint selection, 512-byte packet transfers, tuning, FFT and close. The separate bench test checks all seven waveforms, gain mismatch, short writes and shutdown with a simulated IIO transport. Physical TX still needs verification.

## Shielded bench TX

Open **SDR → Pluto → TX** with Pluto connected by USB to the host. Disconnect RX first. Pick sine, two tone, steps, chirp, square, saw or triangle. Square, saw and triangle use a finite harmonic series. The preview illustrates the pattern and does not measure the output. The fixed choices are 915 or 2450 MHz with a gain setting of −60 dB and 4 MS/s.

Burst requests about 250 ms. Continuous streams non-cyclic blocks as long as the TX screen grants each transfer. USB timing can introduce gaps. Stop, leaving TX or backgrounding the app withdraws permission for further blocks. An in-flight transfer can finish. Always verify shutdown on the bench. If shutdown cannot be confirmed, disconnect radio power. The app does not remotely start TX through Recon or mesh.

## Recon display

Android also lists Pluto under **Sensors → USB**. A mounted disk can coexist with the USB radio. Check the displayed interface status, then open Pluto SDR and allow USB access. The USB list refreshes every second. A serial adapter is a candidate for LiDAR until valid data arrives.

To share the plot, connect Recon locally over Bluetooth, start receiving in the app and select Pluto under **Modules → SDR** on Recon. The app sends 144 peak levels at most five times a second. The display waits after 1.8 seconds without fresh samples. It never tunes or powers the phone's receiver. The spectrum also has a native 128 × 64 rendering for Glass2. Leave the app view to stop streaming. Exit and reopen the Recon module after the feed times out to use its onboard radio.

### Cardputer via OUI Spy S3

For [the encrypted LR bridge](../../../cardputer/BRIDGE.md#pluto-rx-on-the-mesh), connect both USB devices to Cardputer and open **SDR → Pluto → RX → Connect**. Foreground RX enables **Share spectrum with mesh** by default for the configured bridge. On Recon, open **Modules → Pluto RX** after the first frame arrives. This path carries 72 peak levels, center frequency and span at up to about two frames per second. Closing RX stops sharing. No raw samples or tuning commands cross this link.
