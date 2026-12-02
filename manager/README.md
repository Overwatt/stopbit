# Stopbit Manager

A web app that manages several Stopbit gateways from one page. It finds them on your network,
shows their state, copies their settings to and from files, backs the settings up every night,
and updates their firmware. It runs as one small container (Python standard library only).

It never changes a gateway on its own. Reads happen by themselves; every change is shown to
you first and goes out only when you confirm it.

## Run it in Portainer

1. Portainer, Stacks, Add stack, Web editor. Paste [compose.yml](compose.yml).
2. Replace `OWNER` in the image name with the GitHub account the repository is under, in lower case.
   The published image package starts private. Either make it public once (on GitHub: the
   package's settings, visibility), or give Portainer a registry login for `ghcr.io` with a
   token that can read packages.
3. Set `STOPBIT_SCAN` to the ranges your gateways are on, for example `10.20.0.0/24`. The
   value in `compose.yml` is only an example: change it before deploying.
4. Deploy, then open `http://ADDRESS:8080`, with the Docker host's IP address. To open it by a
   name instead, list that name in `STOPBIT_HOSTS` first (see Settings).
5. **Set the app password straight away.** The first password goes to whoever opens the page
   first. While none is set, anyone who can reach the port can claim the app. Deploy it, open
   the page, set the password.
6. Add each gateway with its web password. The password is used once, in your browser, to
   derive a key. The app keeps the key, never the password.

## Settings

All settings are environment variables.

| Variable | Default | Meaning |
|---|---|---|
| `STOPBIT_SCAN` | empty | Ranges to search for gateways, comma-separated, like `10.20.0.0/24,10.20.1.0/24`. |
| `STOPBIT_BACKUP_AT` | `03:30` | Time of day for the daily settings backup, in `TZ`. Empty turns backups off. |
| `STOPBIT_KEEP` | `30` | Backups kept per gateway. The oldest are deleted. |
| `STOPBIT_HOSTS` | empty | Names you open the app by, comma-separated, like `manager.lan`. It always answers to its IP addresses and `localhost`; any other name is refused (421), so a web page cannot reach it by pointing a name of its own at it (DNS rebinding). |
| `STOPBIT_PORT` | `8080` | Port the app listens on inside the container. |
| `STOPBIT_HOST` | `0.0.0.0` | Address it listens on. |
| `STOPBIT_DATA` | `/data` | Where it keeps its files (set by the image). |
| `STOPBIT_WEB` | `/app/web` | Where the page files are (set by the image). |
| `TZ` | `UTC` | Time zone, for the backup time and the times shown. |

Inside a container, keep `STOPBIT_HOST` at its default `0.0.0.0`: the health check probes
`127.0.0.1`. A bind mount for `/data` must be writable by uid 10001 (or use the named volume).

A wrong value stops the app at start with a message naming the variable.

## What is in /data

- `app.json`: the app password's derived sign-in key and its salt, not the password. The key is
  the signing secret: anyone who can read this file can sign requests as the owner, as with `keys.json`.
- `keys.json`: one derived key per gateway. **These keys give full control of each gateway**:
  anyone who can read this file can change that gateway's settings. Protect the volume and
  Portainer itself. Unit passwords are never stored anywhere.
- Backups: a settings file per gateway per night, up to `STOPBIT_KEEP` of each.
- Firmware: the images you upload.
- `format.json`: which layout these files are in. An older version of the app started on data a
  newer one wrote refuses to start and says so, rather than misreading the files. Run the newer
  image again, or restore a copy of the volume from before the upgrade.

Both JSON files are mode 0600 for that reason and written atomically. If either, or `units.json`
(the gateways found), is damaged or not valid the app refuses to start and names the file;
restore it from a copy of the volume, or delete it (for `app.json`, as below; without `keys.json`
or `units.json` the gateways are found or added again, and their passwords added again).

## Forgotten app password

Stop the stack, delete `app.json` in the volume, start it again, and set a new password. The
gateway keys in `keys.json` stay, so the gateways remain managed. Do this promptly: until a
new password is set, the page belongs to whoever opens it first.

## Plain HTTP

The app serves plain HTTP. The app password never crosses the network: the page signs each
request with a key derived from it, and the key itself is not sent. The data the app shows
and sends for each gateway does cross it, readable by anyone on the path. For HTTPS, put a
reverse proxy in front.

The app refuses requests the browser marks `Sec-Fetch-Site: cross-site` or `same-site`, so a
page on another site cannot drive it. A reverse proxy must pass the requests from the page
through unchanged, as same-origin: serve the app on its own host name and do not rewrite or add
that header.

The name check (`STOPBIT_HOSTS`) protects the app behind a proxy only if the proxy passes the
browser's `Host` on: Caddy and Traefik do, nginx does with `proxy_set_header Host $host`. List
the proxy's name for the app in `STOPBIT_HOSTS`. nginx's default instead sends the address it
forwards to (`proxy_pass http://10.0.0.5:8080` sends `Host: 10.0.0.5:8080`), which the app always
accepts, so a page reaching the proxy under any name would get through. A proxy that rewrites
`Host` must refuse other names itself: in nginx, a `server_name` for the app and a default server
that answers everything else with 444.

Bodies are limited: a firmware upload up to 4 MiB, every other request 64 KiB. A reverse proxy
must allow 4 MiB bodies (nginx's default is 1 MB: set `client_max_body_size 4m`).

## Safety rules

- Reads (status, settings, backups) run on their own. They never change a gateway.
- Every change is previewed first: you see exactly what will be written to which gateway, and
  nothing goes out until you confirm.
- Find devices transmits on a port's RS-485 bus. It asks
  you to confirm by typing the port number, and it is refused on ports set to listen-only.

## Firmware

The app installs application images only, chosen by board (N540 or N580). It never takes or
holds an update key, because that would hand it loader-level control too. A unit that has an
update key shows a warning before an install: the file must come from a build made with your
key, or `tools/n540.py update` stops working for that unit. Loader updates are not done from
here: they need the update key, so use `tools/n540.py` (see the main README). A unit started in
its loader is not updated from here either, for the same reason.

The library holds each version once: uploading a version it has with different contents is
refused (delete the old one first); uploading the same file again changes nothing.

## Without Docker (development)

```
cd manager
PYTHONPATH=../tools STOPBIT_DATA=/tmp/stopbit-data STOPBIT_PORT=8080 python3 -m stopbit_manager
```

Then open `http://127.0.0.1:8080`. Tests (no gateway is contacted; they use a fake unit):

```
cd manager/tests
python3 -m unittest -q
```

`test_sim.py` runs the app against the firmware simulator; see its header and
`.github/workflows/tests.yml`.
