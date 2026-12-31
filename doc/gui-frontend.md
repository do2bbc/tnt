# Native GUI frontend protocol

TNT 2.0 exposes a structured frontend protocol for native clients on the same
socket configured by `frontend_socket`. It is available both while TNT runs as
the foreground terminal and while TNT runs with `-d`. It is selected with the
handshake `TNTGUI 1\n`; the existing `tntc` daemon handshake and terminal
stream remain unchanged. In foreground mode, only the structured `TNTGUI`
handshake is accepted on the frontend socket so a second terminal client
cannot replace TNT's local terminal state.

Messages are newline-delimited UTF-8 JSON objects. The server accepts a
maximum of 4095 bytes per request and closes neither the daemon nor the
terminal frontend on malformed GUI requests.

## Client requests

Every request may contain an `id`. Results and errors echo it.

```json
{"type":"hello","id":1,"version":1}
{"type":"snapshot","id":2}
{"type":"connect","id":3,"channel":1,"call":"DB0ABC"}
{"type":"disconnect","id":4,"channel":1}
{"type":"send","id":5,"channel":1,"data":"Hello\r"}
{"type":"input","id":6,"channel":1,"data":"Hello"}
{"type":"select","id":6,"channel":2}
{"type":"mode","id":7,"mode":"monitor"}
{"type":"command","id":8,"data":"VERSION"}
{"type":"backend","id":9}
```

`channel` is zero-based and must be smaller than `tnc_channels`. `send` is
accepted only while the channel is connected. `connect` uses TNT's existing
route expansion and connection machinery.

## Server messages

After the handshake, TNT immediately emits a snapshot:

```json
{
  "type": "snapshot",
  "id": 0,
  "protocol": 1,
  "channels": [
    {
      "id": 1,
      "state": "disconnected",
      "call": "",
      "mycall": "N0CALL",
      "received_frames": 0,
      "sent_frames": 0,
      "unread": false
    }
  ]
}
```

Connection-state changes produce `channel` messages. Received traffic produces
`data` messages with a `role` of `received` or `sent`, locally entered traffic
produces `input` messages, and the
normal AX.25 monitor stream produces `monitor` messages:

```json
{"type":"channel","channel":{"id":1,"state":"connected","call":"DB0ABC",...}}
{"type":"data","channel":1,"data":"received text\r","role":"received"}
{"type":"data","channel":1,"data":"locally sent text\r","role":"sent"}
{"type":"input","channel":1,"data":"sent text\r"}
{"type":"monitor","data":"[CB] 1: DB0ABC > DB0XYZ ctl SABM","role":"header"}
{"type":"monitor","data":"[CB] Frame payload","role":"payload"}
```

The GUI should display a connected channel's remote call in the channel strip.
An unread channel uses uppercase until it is selected, matching TNT's
`not_disp` behavior. On connect, TNT replays the retained input, output and monitor window buffers
before continuing with live events. Clients should therefore build independent
backscroll buffers for each channel and for the monitor.

When TNT is in monitor mode, a native client should replace the channel input
and output panes with the monitor stream and retain only the final status line.
Every live monitor header and body is tagged with the backend that received it,
for example `[CB]` or `[HAM]`, and with `role` set to `header` or `payload`.
This preserves TNT's separate monitor colors while keeping multi-backend
traffic attributable.

Status lines are not synthesized by a native client. TNT sends `status`
messages containing the exact rendered `statwin[channel]` or global `statlin`
text:

```json
{"type":"status","kind":"channel","channel":1,"attribute":79,"data":"CB01 Stat:..."}
{"type":"status","kind":"global","channel":-1,"attribute":79,"data":"*C**01 ... [AFU]"}
```

The `layout` event mirrors TNT's `LINES`/`COLS` allocation:

```json
{"type":"layout","rows":56,"cols":146,"input_lines":8,"output_lines":36,
 "status_lines":1,"monitor_lines":10,"input_length":80}
```

Native frontends must preserve these row ratios instead of using fixed pane
heights. TNT sends another layout event after terminal resize or reinitialization.

`select` is the structured equivalent of pressing a channel key. `mode` switches
the daemon into the traditional command or monitor view; `command` submits a
line to the existing TNT command parser. Requests receive either `result` or
`error` messages. Protocol version 1 is focused on channel and monitor
operation. File transfers, mailbox screens and the remaining specialized legacy
views continue to use `tntc` until later protocol versions. `input` is the
native typeahead-buffer path: TNT feeds every character through the same
prewrite editor used by its terminal client and submits on a synthetic newline.
The `backend` request performs the same switch as the `[AFU]`/`[CB]` status-bar
button in TNT.

For network sockets, use a trusted network and protect access with firewall
rules. Version 1 does not provide transport encryption or authentication.
