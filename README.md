# PIP Monitor — Project 1: Dynamic Data Monitor

A local, real-time monitoring dashboard for the PIP Tag and USB receiver. Lecture 7, slide 13 describes the assignment. Collect sensor data through the USB receiver, send it to an HTTP server you build, and display it as a live line chart on a webpage.

[Project presentation (PowerPoint)](PIP%20Monitor%20Presentation.pptx) · [Project presentation (PDF)](PIP%20Monitor%20Presentation.pdf)

- A **C++17 HTTP server** serving a webpage and an HTTP API.
- A **C++17 collector** that reads the text printed by your professor's `pip_sense.v2` receiver program and POSTs the readings to the server.
- Four continuously updating charts for **temperature, humidity, light, and RSSI**. The **All tags** view draws a separate line per tag. Hover, tap, or use the arrow keys on a chart to inspect a reading.
- A **tag selector**, **time-window selector**, **packet history table**, and **CSV export**.
- An optional **RSSI threshold indicator** for proximity experiments.
- A **synthetic demo mode** so you can run everything before connecting hardware.

No third-party libraries or Internet connection are needed for the app itself. You only need a C++ compiler and Linux-compatible POSIX sockets.

## 1. Compile in your Ubuntu VM

Open a terminal in the project folder and compile the server and collector with `g++`.

```bash
sudo apt update
sudo apt install -y g++
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -o pip_server src/server.cpp
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -o pip_collector src/collector.cpp
```

`make` is an optional shortcut for these two compile commands. Slide 10 shows the separate build for the USB receiver, covered in section 3.

## 2. Run it without hardware first

Terminal 1, from the project folder:

```bash
./pip_server
```

Terminal 2, from the same folder:

```bash
./pip_collector --demo
```

Inside Ubuntu, open **http://127.0.0.1:8080**. You should see the charts move and the **DEMO DATA** indicator. All demo readings are synthetic, not measurements from your PIP Tag.

Stop either process using **Ctrl+C** in its terminal.

## 3. Connect your real PIP Tag and USB receiver

1. Put the battery in your PIP Tag.
2. Plug the receiver into the Mac, then **assign that USB device to Ubuntu** in your VM's USB/device menu.
3. Confirm that Ubuntu can see the device (install `usbutils` and run `lsusb` if needed).
4. Place the course-provided `ReceiverCode` directory, including the source and its headers, at `PIPtagCode/ReceiverCode/`. From the project folder, build `pip_sense.local` for your Ubuntu VM.

```bash
sudo apt install -y libusb-dev
g++ -g -std=gnu++0x -o PIPtagCode/ReceiverCode/pip_sense.local \
    PIPtagCode/ReceiverCode/pip_sense_layer.v2.cpp -lusb
```

Test the receiver on its own from the project folder. Both `l` arguments are lowercase Ls.

```bash
sudo stdbuf -o0 ./PIPtagCode/ReceiverCode/pip_sense.local l l
```

Once you see lines with `TX:`, `RSSI:`, and sensor values, press **Ctrl+C**.

Start the HTTP server in one terminal from the project folder. Port `8081` keeps the live session separate from the demo on port `8080`.

```bash
./pip_server --port 8081
```

In another terminal in the project folder, pipe the receiver output to the collector. Open `http://127.0.0.1:8081` in Ubuntu.

```bash
sudo stdbuf -o0 ./PIPtagCode/ReceiverCode/pip_sense.local l l | ./pip_collector --port 8081
```

To collect from one transmitter, add `--tag` using the ID shown after `TX:` for your tag. The example uses the tag tested with this project.

```bash
sudo stdbuf -o0 ./PIPtagCode/ReceiverCode/pip_sense.local l l | ./pip_collector --port 8081 --tag 03400
```

For privacy and safety, **only the USB receiver process** needs `sudo` if required by its USB permissions. The HTTP server and collector run without root access.

## 4. Example receiver line

Slide 11 shows a receiver output line resembling:

```text
TS:1531162525897 Drop:0 RX:656 TX:03378 RSSI:-34.50 CRC Data: 0c 32 01 6b 03 11 | light: 50 temp: 36.30 humidity: 785
```

The collector reads the named fields and skips the hexadecimal payload. It drops packets marked `BAD CRC` and reports them to the server. The packet panel shows the number of rejected packets reported since the server started, across all tags.

Light and humidity are displayed as raw values. The **Temperature display** control defaults to **Receiver value**. For tags confirmed to use the bundled firmware, select **°C** or **°F**. The receiver prints the raw temperature word divided by 10, and the bundled firmware encodes it in sixteenths of a degree Celsius. Demo temperatures are generated in Celsius. CSV exports keep the original temperature values from the API.

## What the HTTP server supports

| Endpoint | Method | Purpose |
| --- | --- | --- |
| `/` | GET | Dashboard webpage |
| `/api/readings` | GET | Recent readings in JSON |
| `/api/readings?tag=03378` | GET | Readings filtered by tag |
| `/api/tags` | GET | All observed tag IDs |
| `/api/status` | GET | Accepted count, CRC rejection count, and latest arrival |
| `/api/readings` | POST | Accept new measurements |
| `/api/rejections` | POST | Record a discarded packet with `reason=bad_crc` |

POST bodies use `application/x-www-form-urlencoded`, with fields `tag`, `rssi`, `light`, `temperature`, and `humidity`. Optional fields are `source_ts` and `demo=1`.

Example manual test:

```bash
curl -X POST http://127.0.0.1:8080/api/readings \
  -d 'tag=03378&rssi=-42.5&light=50&temperature=23.4&humidity=780&source_ts=1531162525897'
```

## Important details

- **Storage:** Readings are held in the HTTP server's memory (up to the newest 6,000 packets). Restarting the server clears the history. Export CSV before stopping if you need to keep it.
- **Security:** The server listens on `127.0.0.1:8080` by default. It has no authentication, and it should **not** be exposed to the public Internet. You can specify `--port 8081` for both programs. An optional server `--bind` flag is available for an isolated lab network, but increases exposure.
- **RSSI:** Stronger signal (e.g. `-40` compared with `-80`) may indicate a nearer tag, but multipath, orientation, and obstacles can dominate. The app does **not** measure direction or accurate distance.
- **VM:** On Apple Silicon, choose an Ubuntu ARM64 VM. Your professor's **source code** may be recompiled there if it supports that architecture. A precompiled x86 program cannot run natively in an ARM64 VM.
- **Browser access:** Open `http://127.0.0.1:8080` for the demo or `http://127.0.0.1:8081` for the live session inside Ubuntu. Access from the host browser depends on your VM's network and port-forwarding settings.

## Test

After compiling both programs, run the smoke test from the project folder.

```bash
sudo apt install -y curl python3
bash tests/smoke.sh
```

The test starts the server on a separate port, submits sample lines from the lecture output, and verifies the JSON API and static files. `make test` is an optional shortcut that compiles the programs and runs the same test.

## Files

```text
pip-monitor/
├── Makefile
├── README.md
├── src/
│   ├── server.cpp       # Self-built HTTP server
│   └── collector.cpp    # Reads PIP receiver output and POSTs it
├── web/
│   ├── index.html       # Dashboard layout
│   ├── styles.css       # Dashboard appearance
│   └── app.js           # Live polling, charts, CSV, threshold UI
└── tests/
    └── smoke.sh         # Integration checks
```
