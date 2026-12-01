# T5Jool directory

The server browser lists matches from two directories: the OpenBLOPS one
(`bo1_directory`) and this one (`bo1_directory2`, default from
`T5JOOL_DIRECTORY` in `src/t5jool_version.h`). A hosted public match is
published to both; a match found on both is shown once.

`t5jool_directory.py` speaks the game's T5IX1 protocol: host list, NAT
hole-punch for direct joins, and a UDP relay when direct fails. Python 3.8+,
standard library only.

## Install (Debian/Ubuntu VPS)

```sh
sudo mkdir -p /opt/t5jool
sudo cp t5jool_directory.py /opt/t5jool/
sudo cp t5jool-directory.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now t5jool-directory
sudo ufw allow 3076/udp; sudo ufw allow 3100:3115/udp       # or the provider's firewall panel
journalctl -u t5jool-directory -f   # hosts, joins and relays
```

Ports: 3076 is the directory, 3100-3115 are relays (one per joining player
that needs one). Change both in the service file and in `bo1_directory2`.

## Test from the game

```
+set bo1_directory2 IP:3076     (no rebuild needed)
directory_status                (console: rows per directory)
```
`+set bo1_directory2 ""` turns it off.
