# Fallback EDIDs

When the live EDID read of the monitor the firmware lit fails, VermilionAccel makes an EDID from the timing the display
engine scans out at that moment (`phxedid::fromOtg` in `src/vermilion-boot/PhxEdid.h`): that size, refresh and sync,
the name "Display", no serial number and no physical size. `ioreg -l | grep phx-edid-made` then says `Yes`.

The built-in EDIDs below are served when that is not possible (the timing registers make no sense, the refresh cannot be
measured, or the timing does not fit an EDID 1.3: wider than 4095 pixels, a pixel clock over 655 MHz or a line rate over
254 kHz, such as 3440x1440 at 144 Hz or 1080p at 240 Hz), for the second monitor, with the DisplayPort monitor's 60 /
144 Hz mode list armed, and with the boot-arg `-phxedidstatic`. CoreDisplay needs display attributes in every case. They
are `kPhxEDID` in `src/vermilion-accel/accel/phxfb.cpp` (an Acer KG241Q S, HDMI) and `kAocEdid` in
`src/vermilion-accel/accel/phxhead.h` (an AOC 24G2W1G4, DisplayPort).

They are **generic examples of those two models, not anyone's monitor**: in this repository the serial number fields
were cleared (the ID serial number, bytes 12-15, set to 0; the 0xFF "display serial number" descriptor emptied to the
spec's empty string, 0x0A followed by 0x20 padding) and the base block checksum (byte 127) recomputed. Everything else
(manufacturer, product code, timings, ranges, the CTA extension) is unchanged. A monitor's own EDID always wins when
it can be read.
