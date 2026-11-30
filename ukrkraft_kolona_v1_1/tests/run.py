"""Host simulation only; this does not compile against the ESP32 SDK."""
import csv
import io
import json
import re
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix="ukrkraft-tests-") as folder:
    temp = Path(folder)
    for name in ("WiFi", "WebServer", "ElegantOTA", "Preferences", "OneWire",
                 "DallasTemperature", "esp_task_wdt", "Wire", "Adafruit_GFX",
                 "Adafruit_SSD1306", "BluetoothSerial"):
        (temp / f"{name}.h").write_text('#include "stubs.h"\n')
    for name in ("auto_test", "features_test", "modes_test", "stream_test", "relay_test"):
        binary = temp / name
        subprocess.run(["clang++", "-std=c++17", "-Wall", "-Wextra", "-Wno-unused-parameter",
                    "-I", str(temp), "-I", str(root / "host"),
                    str(root / f"host/{name}.cpp"), "-o", str(binary)], check=True)
        result = subprocess.run([str(binary)], text=True, capture_output=True)
        if result.returncode:
            print(result.stderr, flush=True)
            result.check_returncode()
        payloads = [json.loads(line) for line in result.stdout.splitlines()]
        if name == "stream_test":
            report, exported, status = payloads
            assert len(report["samples"]) == 600
            assert report["meta"]["id"] == 42 and '\n' in report["meta"]["label"]
            assert report["samples"][0] == [864000, 78.3, "BODY", 4000, True, 100000]
            assert report["samples"][-1] == [866995, 78.3, "TAILS", 4000, False, 100599]
            records = list(csv.reader(io.StringIO('\n'.join(line for line in exported.splitlines() if re.match(r"\d+,", line)))))
            assert len(records) == 600 and all(len(row) == 6 for row in records)
            assert records[0] == ['864000', '78.30', 'BODY', '4000.00', '1', '100000.00']
            assert records[-1] == ['866995', '78.30', 'TAILS', '4000.00', '0', '100599.00']
            meta_line = next(line for line in exported.splitlines() if line.startswith('#meta,'))
            summary_line = next(line for line in exported.splitlines() if line.startswith('#summary,'))
            assert json.loads(meta_line[6:]) == report["meta"]
            assert json.loads(summary_line[9:]) == report["summary"]
            assert status["mode"] == "IDLE"
        print(result.stderr.strip())
    print("API responses parse as JSON: OK")
subprocess.run(["node", str(root / "web_test.cjs")], check=True)
