# ps5-direct-transfer

Fast file transfers to a jailbroken PS5 over a direct Ethernet cable, while the
console stays on Wi-Fi for everything else.

`ethftp.elf` is a single payload that:

- brings up the PS5's unused `eth0` with the address `10.55.0.2/30`, without
  touching Wi-Fi or the default route
- checks the link every 2 seconds and restores it if the system resets it
- serves FTP on `10.55.0.2:2122` only, using a patched
  [ftpsrv](https://github.com/ps5-payload-dev/ftpsrv)
- installs pkg files straight from the PC, without copying them to the PS5 first

Launching it again replaces the running copy. It can run next to a stock
`ftpsrv` on port 2121.

## Build

Needs the [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk), expected in
`~/.local/opt/ps5-payload-sdk` unless `PS5_PAYLOAD_SDK` is set.

```sh
make
```

## PC setup

Connect the cable, then give the PC's port the other address of the link.

### Linux

This uses NetworkManager; replace `eno1` with your interface.

```sh
nmcli con add type ethernet ifname eno1 con-name ps5-direct \
  ipv4.method manual ipv4.addresses 10.55.0.1/30 ipv4.never-default yes \
  ipv6.method disabled connection.autoconnect yes
nmcli con up ps5-direct
```

### Windows

The Windows steps in this README have not been tested on a Windows PC yet.

Open PowerShell as administrator and find the name of the port the PS5 is
plugged into:

```powershell
Get-NetAdapter -Physical
```

Set its address, replacing `Ethernet` with that name. Don't pick the adapter you
use for internet, since this replaces its settings.

```powershell
netsh interface ipv4 set address name="Ethernet" source=static address=10.55.0.1 mask=255.255.255.252 store=persistent
```

The setting survives reboots. To undo it:

```powershell
netsh interface ipv4 set address name="Ethernet" source=dhcp
```

## Run

Get `ethftp.elf` from the
[latest release](https://github.com/mja00/ps5-direct-transfer/releases/latest)
or build it, then send it once to an ELF loader, using the PS5's Wi-Fi address.

Linux:

```sh
socat -t 5 - TCP:PS5_WIFI_IP:9021 < ethftp.elf
```

Windows, in PowerShell from the folder with the ELF:

```powershell
$elf = [IO.File]::ReadAllBytes("$PWD/ethftp.elf")
$tcp = New-Object Net.Sockets.TcpClient('PS5_WIFI_IP', 9021)
$tcp.GetStream().Write($elf, 0, $elf.Length)
$tcp.Client.Shutdown('Send')
Start-Sleep 5
$tcp.Close()
```

Then connect any FTP client to `ftp://10.55.0.2:2122`:

```sh
curl -T file.bin ftp://10.55.0.2:2122/data/
```

In PowerShell, type `curl.exe` instead of `curl`. For a graphical client, use one
with passive mode, such as WinSCP or FileZilla. The built-in `ftp.exe` only does
active mode, which Windows Firewall may block.

Do not use a client that splits one file into several upload streams: the server
sets the file length when each stream ends, which can corrupt the file.

## Install pkg files

`pkg-install.py` needs Python 3.8 or later and nothing else. With `ethftp`
running on the PS5:

```sh
python3 pkg-install.py game.pkg update.pkg
```

It serves the files to the PS5 over the cable, starts each install and shows its
progress. The PS5 reads the pkg from the PC while installing, so keep the script
running until it says `installed`.

The PS5 connects to the PC on TCP port 8123 (change it with `--port`), so the
PC's firewall has to allow that. With `ufw`, replacing `eno1` with your interface:

```sh
sudo ufw allow in on eno1 to any port 8123 proto tcp
```

The PS5 only accepts fake-signed pkgs if your jailbreak setup supports them.

Any FTP client can also start an install from a URL the PS5 can reach, using
`SITE PKGINST <url> [title]`. It replies with the content ID, and
`SITE PKGSTAT <content id>` then reports the status, downloaded bytes, total
bytes and error code.

## Autoload

Install it in [Payload Manager](https://github.com/itsPLK/ps5-payload-manager)
through its upload API:

```sh
curl -X POST -H 'X-PLDMGR-Request: 1' \
  -H 'Content-Type: application/octet-stream' --data-binary @ethftp.elf \
  'http://PS5_WIFI_IP:8084/manage:upload?filename=ethftp.elf&mode=new'
```

In PowerShell:

```powershell
curl.exe -X POST -H "X-PLDMGR-Request: 1" -H "Content-Type: application/octet-stream" --data-binary "@ethftp.elf" "http://PS5_WIFI_IP:8084/manage:upload?filename=ethftp.elf&mode=new"
```

Then add `ethftp` to the sequence on its Autoload page. Use `mode=replace` to
update an installed copy. Copying the ELF into `payloads/local/` over FTP does
not work, because Payload Manager 0.6.6 only lists payloads in their own folder.

## Performance

Single runs over a gigabit link, one FTP stream, writing to `/data`:

| Upload of one 4 GB file | MB/s |
|---|---|
| stock ftpsrv | 84.9 |
| ethftp | 117.6 |

Write speed on `/data` depends on the block size: 128 KB blocks reach 44 MB/s and
4 MB blocks 221 MB/s. Stock ftpsrv writes whatever each receive returns, while
ethftp receives and writes 4 MB blocks in parallel.

## Troubleshooting

- **No reply from `10.55.0.2`:** check that the PC's port has the address
  `10.55.0.1` (Linux: `nmcli con up ps5-direct`, Windows: `ipconfig`), then
  launch `ethftp.elf` again.
- **Turn the link off:** reboot the PS5 without autoloading `ethftp`.
- **pkg install fails:** `0x80B224xx` means the PS5 got an HTTP error, such as
  `0x80B22404` for 404. Run `pkg-install.py -v` to see what the PS5 requests.
- **Rest mode** is untested.

## Layout

- `main.c`: entry point, link watcher and FTP server loop
- `ethlink.c`: `eth0` setup
- `ftpsrv/`: ftpsrv at upstream commit `0bda5c6`, plus our patch. The upload path
  is in `src/io-recv.c` and the pkg commands in `src/cmd-pkg.c`; `ftp_serve` also
  takes a bind address.
- `pkg-install.py`: PC side of the pkg installer
- `ifprobe.c`: prints the PS5's network interfaces, changes nothing
- `bench.c`: measures `/data` write speed, then network receive speed on port 9555

## License

GPL-3.0-or-later, like ftpsrv. See `LICENSE`.
