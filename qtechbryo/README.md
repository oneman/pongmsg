# Qtechbryo

Chat over ping. Every ICMPv6 echo request can carry a payload, so Qtechbryo puts your message in one, and announces the ones you get like breaking news.

![Qtechbryo](docs/screenshot.png)

- A ping makes a sound on PipeWire. One that carries printable ASCII text goes across the bottom of the screen, and is read out loud with espeak-ng.
- Every address has its own chat, its own log, a window of its own if you like, and a name of up to 47 printable ASCII characters.
- It lives in the tray. The icon turns red when there is something to read. Click it for the window, middle-click it to turn the sounds on or off.
- Names are imported and exported as `name@address`, one per line.

There is no encryption and no proof of who sent what: anyone on the way can read a ping, and anyone can send one.

## Shortcuts

| Keys | Action |
| --- | --- |
| `Enter` | Send the message |
| `Ctrl+N` | New chat |
| `Ctrl+Up` / `Ctrl+Down` | Switch chats |
| `Ctrl+R` | Rename |
| `Ctrl+O` | Own window |
| `Ctrl+M` | Turn sounds on or off |
| `Ctrl+I` / `Ctrl+E` | Import / export names |
| `Ctrl+,` | Settings |
| `F1` / `Ctrl+?` | Show or hide the shortcuts |
| `Ctrl+W` | Close the window and stay in the tray |
| `Ctrl+Q` | Quit |

`qtechbryo --hidden` starts in the tray without a window, for starting it with the desktop.

## Files

- `~/.local/share/qtechbryo/logs/`: one log per address. The first 4096 messages are saved, counting all chats, sent and received.
- `~/.local/share/qtechbryo/names`: the names.
- `~/.config/qtechbryo/config.ini`: the settings, including `log_limit` and `volume` (0 to 1).

## Building

Needs CMake, Qt 6, layer-shell-qt, and PipeWire. espeak-ng reads the messages out.
From the top of the pongmsg repo:

```bash
make qtechbryo
make qtechbryo-test
make qtechbryo-install
```

Seeing pings takes a network privilege, which only the small `qtechbryo-capture` gets, and gives up once it is listening. The last step installs to `~/.local` and grants it with sudo. The Arch package in `packaging/` grants it by itself.

## License

MIT
