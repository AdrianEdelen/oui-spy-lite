# CELL on Recon

This experimental receiver needs both the Recon display app and the C5 ESP-SDR image with the CELL capability. The C5 scanner and FPV slots stay separate. The two app images are not whole-chip flash images.

Open **Modules → CELL** to start scanning automatically. The C5 checks for LTE FDD normal cyclic prefix synchronization in the overlapping B1/4/66 downlinks, B30 and B7. It tries 5 MHz centers first, then finer channels, with repeated short snapshots and frequency error hypotheses. Tap ALL to cycle ranges, HOLD to pause, the page counter to change pages or a result for its sync scores, hit count and age. The scores measure correlation, not dBm. The display keeps up to 32 pairs of frequency and physical cell ID. IDs can repeat between sites.

Opening CELL gives the C5 to LTE until you exit. This temporarily interrupts C5 coverage. Wardrive stays enabled and gets the C5 back automatically. Reopening CELL keeps previous observations and their age until reboot.

Wardrive does not run LTE scans in the background. Only the separate CELL module requests LTE samples.

With SD and sensor logging enabled, hits go to sensors.jsonl under the card's log session. The unit is C5 and the sensor is lte. The coordinates, when available, are the receiver's fix. They do not locate the transmitter. No subscriber identifiers, SIM, registration or cellular transmission are involved. This build does not decode operator, TAC, global cell identity or NR.

The C5 source is patch 0004 in firmware/esp-sdr-c5. Run main/recon/cell_test.py from the patched ESP-SDR checkout with Python, NumPy and a C compiler. An optional argument accepts the B28LTEcapture.bb recording from https://github.com/Oluwanifemilua/4G-LTE-Cell-Search-MIB-and-SIB1-recovery for baseband replay. The C5 cannot tune that recording's original RF frequency. Live LTE synchronization was observed on Recon. The 20 MS/s capture may show the same signal on multiple tunings. Do not infer the number or location of physical towers from these observations.

## Connected app

Open **Devices → Cell** on the phone or **CELL** on the head unit. The app sends `cell open` to a connected Recon, then `cell poll` once per second. Each response contains scanner status and up to four rotating observation records. Leaving the page sends `cell close`. If the app disappears, an eight-second timeout closes a phone-launched session. Opening CELL locally or tapping the Recon screen gives the hardware control, so a phone disconnect leaves that session running.

Tap a row for current and peak PSS/SSS correlation, physical cell ID group and NID2, correction hypothesis, possible downlink channel numbers and first/last observation times estimated from receiver ages. Channel numbers follow [3GPP TS 36.101 table 5.7.3-1](https://www.etsi.org/deliver/etsi_ts/136100_136199/136101/17.14.00_60/ts_136101v171400p.pdf#page=189) for the supported scan plan. They assume the tuning is the carrier center. The copy button exports the currently received rows as CSV. The list is bounded to 32 observations and does not replace the SD log.
