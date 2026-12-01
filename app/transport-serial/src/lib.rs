//! USB CDC transport for LeekWallet.
//!
//! The device shares this port with its console logs, so framing has to be
//! findable in a stream that also carries text. Every frame is preceded by a
//! two-byte sync marker, and a reader that loses sync scans forward to the next
//! one rather than misparsing. See `src/protocol.c` and docs/PROTOCOL.md.
//!
//! ```text
//! ┌──────┬──────┬────────┬─────────────┐
//! │ 'L'  │ 'K'  │ len:u16│ type + CBOR │
//! └──────┴──────┴────────┴─────────────┘
//! ```
//!
//! The split here follows `leek-transport-ble`: `wire` is pure and unit-tested,
//! and the backends are the platform plumbing, kept as small as they can be
//! because they cannot be tested without hardware.
//!
//! There are two backends because there are two ways to reach a CDC-ACM device
//! worth having. On desktop the OS presents one as a character device and the
//! `serialport` crate opens it (`transport`). On Android nothing may open
//! `/dev/ttyACM*` unrooted; the device is reached through the Java USB Host
//! API, behind a permission the user grants per device, and
//! `tauri-plugin-serialplugin` carries that Kotlin into the APK (`android`).
//! Exactly one is compiled; both expose the same `PortInfo`, the same
//! `TransportError` and the same `send`/`recv`, so nothing above this crate
//! knows which it is talking to.

pub mod error;
pub mod wire;

#[cfg(feature = "serialport")]
pub mod transport;

#[cfg(feature = "android")]
pub mod android;

// Both define `list_ports`, and silently picking one would mean a build that
// quietly used the wrong way of reaching the device. Better to refuse.
#[cfg(all(feature = "serialport", feature = "android"))]
compile_error!(
    "features `serialport` (desktop) and `android` (tauri-plugin-serialplugin) \
     are alternative backends for the same transport; enable exactly one"
);

pub use error::TransportError;
pub use wire::{
    encode_frame, FrameDecoder, WireError, FRAME_ENC_REQUEST, FRAME_ENC_RESPONSE, FRAME_ERROR,
    FRAME_REQUEST, FRAME_RESPONSE, MAX_FRAME, SYNC,
};

#[cfg(feature = "serialport")]
pub use transport::{list_ports, SerialTransport};

#[cfg(feature = "android")]
pub use android::{list_ports, UsbTransport};

/// Espressif's vendor ID. Used to rank ports, never to trust one: a matching
/// VID says something about the cable, not about what is on the other end.
///
/// Shared by both backends, and the reason it is public: on Android the same
/// number goes into the enumeration filter, and two copies of it would be one
/// copy too many.
pub const ESPRESSIF_VID: u16 = 0x303A;

/// The RP2350 touch board (firmware/ports/rp2350/firmware): Raspberry Pi's
/// VID with the pico-sdk's CDC PID, which any pico-sdk serial device also
/// uses. Like the VID above it ranks a port and proves nothing. The board
/// has two CDC ports: the protocol first (interface 0), its log second, so
/// within one board the lower-named port is the one to open.
pub const RASPBERRY_PI_VID: u16 = 0x2E8A;
pub const LEEK_RP2350_PID: u16 = 0x0009;

/// The ELECROW AI Camera (firmware/ports/aicam): its one USB-C port is a
/// CH340K USB-to-serial chip on the ESP32-S3's UART0. The IDs are WCH's, on
/// countless other boards and cables: a rank again, never an identity.
pub const WCH_VID: u16 = 0x1A86;
pub const CH340_PID: u16 = 0x7522;

/// Whether a USB serial port with these IDs is worth offering first.
pub fn likely_board(vid: u16, pid: Option<u16>) -> bool {
    vid == ESPRESSIF_VID
        || (vid == RASPBERRY_PI_VID && pid == Some(LEEK_RP2350_PID))
        || (vid == WCH_VID && pid == Some(CH340_PID))
}

/// Whether DTR and RTS must stay as the OS raised them on open.
///
/// A USB-to-serial chip drives the ESP32's EN and IO0 through the usual two
/// transistors: RTS without DTR holds EN low, so the chip stays in reset for
/// as long as the port is open (measured on the AI Camera, 2026-11-30), and
/// DTR without RTS holds IO0 low, which that board reads as its Back key.
/// Both raised, as Linux, macOS and Windows open a port, is neither.
pub fn keep_modem_lines(vid: u16, pid: Option<u16>) -> bool {
    vid == WCH_VID && pid == Some(CH340_PID)
}

/// One attached device, as far as a chooser needs to know it.
///
/// `name` is the platform's own handle for the port — a `/dev/tty*` path on
/// desktop, a `UsbDevice.deviceName` on Android — and is what `open` takes. It
/// is not a stable identity across replugs on either platform, which is why
/// nothing but the immediately following `open` may hold onto it.
#[derive(Debug, Clone)]
pub struct PortInfo {
    pub name: String,
    pub description: String,
    /// True when the USB IDs match a board (`likely_board`).
    pub likely_device: bool,
}

#[cfg(test)]
mod likely_board_tests {
    use super::*;

    #[test]
    fn ranks_both_boards() {
        assert!(likely_board(0x303A, Some(0x1001)));
        assert!(likely_board(0x303A, None));
        assert!(likely_board(0x2E8A, Some(0x0009)));
        assert!(!likely_board(0x2E8A, Some(0x000A)));
        assert!(!likely_board(0x2E8A, None));
        assert!(!likely_board(0x10C4, Some(0xEA60)));
        assert!(likely_board(0x1A86, Some(0x7522)));
        assert!(!likely_board(0x1A86, Some(0x7523)));
    }

    #[test]
    fn modem_lines_kept_only_on_the_ch340() {
        assert!(keep_modem_lines(0x1A86, Some(0x7522)));
        assert!(!keep_modem_lines(0x303A, Some(0x1001)));
        assert!(!keep_modem_lines(0x2E8A, Some(0x0009)));
        assert!(!keep_modem_lines(0x1A86, None));
    }
}
