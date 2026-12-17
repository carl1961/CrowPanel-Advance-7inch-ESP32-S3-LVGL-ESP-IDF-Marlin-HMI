import argparse
import sys
import time
from datetime import datetime
from pathlib import Path

try:
    import serial
except ImportError:
    print("Missing pyserial. Install it with: pip install pyserial", file=sys.stderr)
    sys.exit(1)


def should_keep(line: str) -> bool:
    if "HEALTH" in line:
        return True
    if "Guru Meditation Error" in line or "Rebooting..." in line or "ESP-ROM:" in line:
        return True
    # Match ESP-IDF warning/error log tags like "W (17458)" or "E (1234)"
    stripped = line.lstrip()
    if stripped.startswith(("W (", "E (")):
        return True
    return False


def main() -> int:
    parser = argparse.ArgumentParser(description="Filter CrowPanel HEALTH/W/E serial logs to a file.")
    parser.add_argument("--port", default="COM21", help="Serial port (default: COM21)")
    parser.add_argument("--baud", type=int, default=115200, help="Baud rate (default: 115200)")
    parser.add_argument("--out", default="health_48h.log", help="Output log file path")
    args = parser.parse_args()

    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)

    print(f"Logging HEALTH / W / E lines from {args.port} @ {args.baud} -> {out_path}")
    print("Press Ctrl+C to stop.\n")

    with out_path.open("a", encoding="utf-8", errors="replace") as log_file:
        while True:
            try:
                with serial.Serial(args.port, args.baud, timeout=1.0) as ser:
                    while True:
                        raw = ser.readline()
                        if not raw:
                            continue
                        text = raw.decode("utf-8", errors="replace").rstrip("\r\n")
                        if not text:
                            continue
                        if should_keep(text):
                            ts = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
                            stamped = f"[{ts}] {text}"
                            print(stamped, flush=True)
                            log_file.write(stamped + "\n")
                            log_file.flush()
            except serial.SerialException as exc:
                ts = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
                msg = f"[{ts}] [LOGGER_WARN] Serial error on {args.port}: {exc} (retrying in 2s)"
                print(msg, flush=True)
                log_file.write(msg + "\n")
                log_file.flush()
                time.sleep(2.0)
            except KeyboardInterrupt:
                ts = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
                msg = f"[{ts}] [LOGGER_INFO] Stopped by user."
                print("\n" + msg, flush=True)
                log_file.write(msg + "\n")
                log_file.flush()
                return 0


if __name__ == "__main__":
    raise SystemExit(main())