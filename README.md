<p align="center"><img src="https://raw.githubusercontent.com/nextscript/LLama-Share/refs/heads/main/icon.png" width="350" height="350"></p>

# Llama Share

Shares a running llama.cpp model via a one-time link. The guest uses it in Pi or Oh My Pi through a local, OpenAI-compatible API. Requests travel directly between the two computers over an encrypted WebRTC DataChannel. Specification: [Llama_Share_Implementation.md](Llama_Share_Implementation.md)


## Building

Requirements: Visual Studio 2022 (Build Tools, C++), CMake 3.24 or later, Ninja, Git and Qt 6 with WebSockets. CMake downloads libdatachannel and MbedTLS on the first run.

```powershell
.\build.ps1 -QtDir C:\Qt\6.10.3\msvc2022_64 -Test
```

The finished programs are then in `dist\` and, packed for sharing, in `LlamaShare.zip`. Host and guest use the same ZIP:

| Program | Purpose |
| --- | --- |
| `LlamaShare.exe` | Desktop app with host and client mode (`--host`, `--client` or an invitation link as argument) |
| `llamashare-signaling.exe` | Signaling service |
| `llamashare-cli.exe` | Host and client without a UI, for tests |
| `Start Pi.cmd` | Starts Pi on the guest with the shared model |

If the MSVC runtime is missing on another computer, run `vc_redist.x64.exe` from the same folder there once.

<h2>Screenshots</h2>

<table>
  <tr>
    <td width="50%" align="center">
      <img src="screenshots/host.PNG" width="100%">
    </td>
    <td width="50%" align="center">
      <img src="screenshots/client.PNG" width="100%">
    </td>
  </tr>
</table>

### Automatically on GitHub

`.github/workflows/build.yml` builds on every push to `main` or `master`, on pull requests, on `v*` tags and on demand (**Actions → Build → Run workflow**). The ZIPs for Windows (x64), Linux (x64, glibc 2.39 or later, e.g. Ubuntu 24.04) and macOS (Apple Silicon, macOS 13 or later) are then listed under **Artifacts** of that run.

A `v*` tag also publishes a [release](https://github.com/nextscript/LLama-Share/releases) with all three ZIPs, provided all builds and tests pass. First set the same version in `CMakeLists.txt`, then:

```powershell
git tag v0.1.0
git push origin v0.1.0
```

The macOS app is not notarized. After unpacking, run `xattr -dr com.apple.quarantine LlamaShare` once. The command-line programs are in `LlamaShare.app/Contents/MacOS`.

## Trying it out on one computer

1. Start `llama-server -m model.gguf --jinja --parallel 1` (port 8080).
2. `LlamaShare.exe --host`: click **Test**, choose a model, then **Start sharing** and **Copy invitation link**.
3. `LlamaShare.exe --client`: paste the link, then **Connect**.
4. Copy the configuration and paste it under `providers` in the agent's file. Click **Copy token for PowerShell**, run the command in a terminal and start the agent there.

As long as the signaling address belongs to this computer (`ws://127.0.0.1:8790`), the host starts the service itself.

For guests on the same home network, enter the host computer's IP address in the settings under **Signaling service**, e.g. `192.168.0.200`. The app adds `ws://` and port 8790. Windows Firewall must allow LlamaShare.exe on private networks. Signaling traffic is unencrypted in this case, model requests remain encrypted via WebRTC.

The token changes with every session. If the host ticks **Also use as a fixed key for guests** next to the **llama.cpp API key**, the guest receives that key. It stays the same, so the guest only sets it once. The entry in the file can stay as long as the port and model are the same.

## Over the internet

**The easiest way:** click **Start internet sharing** in the host view. The app starts the signaling service and a Cloudflare Quick Tunnel and shares the selected model. If `cloudflared` is missing, the app downloads it once and checks Cloudflare's signature. The tunnel ends with the app. `Start internet sharing.cmd` does the same through a console window. No account is needed. The public address changes with every start and is part of the invitation link. According to Cloudflare, Quick Tunnels are meant for testing and have no uptime guarantee. A permanent address requires a Cloudflare account with a domain.

On Linux and macOS, install `cloudflared` yourself so that it is in the `PATH`.

### Your own service

Both sides must be able to reach the signaling service via `wss://`. The host enters the address in the settings, the guest receives it with the link.

```powershell
# The service terminates TLS itself (on Windows only with an RSA key)
llamashare-signaling --listen 0.0.0.0 --port 443 --cert fullchain.pem --key privkey.pem

# or on loopback behind a TLS proxy such as Caddy or cloudflared
llamashare-signaling --port 8790
```

The service reads secrets from the environment:

| Variable | Effect |
| --- | --- |
| `LLAMASHARE_TURN_KEY_ID`, `LLAMASHARE_TURN_API_TOKEN` | Cloudflare Realtime TURN. The service issues short-lived credentials for each accepted invitation (`--turn-ttl`, default 12 hours). |
| `LLAMASHARE_HOST_SECRET` | Only hosts with this secret may open sessions. Recommended for a public service with TURN, otherwise strangers will use up your TURN quota. |

You can use your own TURN server via `--ice-servers file.json` or in the app's settings. TURN only works over UDP, because libjuice speaks neither TCP nor TLS to the TURN server.

## Security

- The invitation link contains a one-time code (80 bits). Two values are derived from it: a token for the signaling service and a key that the service never sees. Both sides sign their connection data with the key. The link is a secret and is meant for the guest only.
- The host only accepts `GET /v1/models` and `POST /v1/chat/completions` for the shared model. It rebuilds every request from allowed fields. llama.cpp extensions such as `grammar` or `chat_template_kwargs` are dropped, images and audio are rejected.
- The host can technically read the guest's prompts, file contents and tool results, because inference runs there.
- On Windows the app stores API keys and passwords encrypted with DPAPI. On Linux and macOS it does not store them, they have to be entered again after a restart.

## Structure

| Folder | Contents |
| --- | --- |
| `src/core` | Protocol, WebRTC, host bridge, local HTTP server, sessions |
| `src/app` | Qt user interface |
| `src/signaling` | Signaling service |
| `src/cli` | Command line |
| `guest` | Start script for Pi on the guest |
| `tests` | Unit tests, end-to-end tests with real WebRTC and TURN, UI tests |

## License

[MIT](LICENSE)
