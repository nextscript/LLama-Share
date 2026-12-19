<p align="center">
  <img src="logo.png" alt="Header">
</p>

[![latest release](https://img.shields.io/github/v/release/nextscript/LLama-Share)](https://github.com/nextscript/LLama-Share/releases/latest)

# Llama Share

Shares a running llama.cpp model via one-time links. Up to four guests (adjustable) use it in Pi or Oh My Pi through a local, OpenAI-compatible API. Requests travel directly between the computers over encrypted WebRTC DataChannels. The same connection can also carry files in both directions and the MCP tools that one side has approved for the other.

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
| `llamashare-cli.exe` | Host, client and MCP diagnostics without a UI |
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

`.github/workflows/build.yml` builds on pull requests, on `v*` tags and on demand (**Actions → Build → Run workflow**). The ZIPs for Windows (x64), Linux (x64, glibc 2.39 or later, e.g. Ubuntu 24.04) and macOS (Apple Silicon, macOS 13 or later) are then listed under **Artifacts** of that run.

A `v*` tag also publishes a [release](https://github.com/nextscript/LLama-Share/releases) with all three ZIPs, provided all builds and tests pass. First set the same version in `CMakeLists.txt`, then:

```powershell
git tag v1.0.0
git push origin v1.0.0
```

The macOS app is not notarized. After unpacking, run `xattr -dr com.apple.quarantine LlamaShare` once. The command-line programs are in `LlamaShare.app/Contents/MacOS`.

## Trying it out on one computer

1. Start `llama-server -m model.gguf --jinja --parallel 1` (port 8080).
2. `LlamaShare.exe --host`: click **Test**, choose a model, then **Start sharing** and **+ Invitation**. The link is now in the clipboard.
3. `LlamaShare.exe --client`: paste the link, then **Connect**.
4. Copy the configuration and paste it under `providers` in the agent's file. Click **Copy token**, run the command in a terminal and start the agent there.

As long as the signaling address belongs to this computer (`ws://127.0.0.1:8790`), the host starts the service itself.

For guests on the same home network, enter the host computer's IP address in the settings under **Signaling service**, e.g. `192.168.0.200`. The app adds `ws://` and port 8790. Windows Firewall must allow LlamaShare.exe on private networks. Signaling traffic is unencrypted in this case, model requests remain encrypted via WebRTC.

The token stays the same when the connection is restored, but changes with every new invitation. If the host ticks **Also use as a fixed key for guests** next to the **llama.cpp API key**, the guest receives that key. It stays the same, so the guest only sets it once. The entry in the file can stay as long as the port and model are the same.

## Several guests

- Every guest needs an invitation of their own. The link works once. The default limit is four guests; it can be changed in the settings under **Guests**. Lowering it disconnects nobody.
- Connections and computing time are separate things: all guests share the model. With `--parallel 1` their requests are answered one after the other, taking turns between guests. Only raise **Parallel requests** if llama-server runs with the same `--parallel` value. Llama Share never uses more than the slots the server reports.
- If a guest's connection drops, it returns on its own, without a new link. Its slot stays reserved for two minutes and its access is valid for 24 hours (both adjustable). Local address and token stay the same meanwhile, so the agent does not have to be set up again. Answers that were interrupted are reported as errors and never repeated automatically.
- **Remember this connection** also allows this after the guest's app was restarted (Windows only, stored encrypted).
- The red button next to a guest disconnects it. **Revoke access** in its settings also makes the old access worthless. There you also set what a guest may use: model, files and single MCP tools.

Guests with version 0.1.0 can still connect, but cannot reconnect or use MCP and files. An older signaling service only supports one guest.

## Files

Under **Files**, drop files onto the window or choose them, in either direction. The other side has to accept each file. Existing files are never overwritten, the new one gets a number. After the transfer, the SHA-256 checksum is compared. Transfers can be paused. If the connection is interrupted, they can continue from where they stopped, as long as neither app was closed. Files only travel between host and guest, never from guest to guest, and received files are neither opened nor unpacked.

Over a TURN relay, large files use up the relay's quota. The app then says so.

## MCP tools

Under **MCP** you add servers: programs on this computer (stdio) or addresses (Streamable HTTP). Their tools are discovered automatically. Server programs and their runtimes such as Node.js or Python must already be installed. Configurations of other programs can be imported; imported servers stay off until you enable them.

**For your own agent:** Llama Share offers the tools of all enabled servers at `http://127.0.0.1:8788/mcp`, protected with a token and only reachable from this computer. **Connect agent…** shows the entry for `~/.pi/agent/mcp.json` or `~/.omp/agent/mcp.json`, copies it or adds it after a confirmation (with a backup of the old file). Tested with Pi 1.7.0 and Oh My Pi 18.12.6. The model must support tool calls (`--jinja`).

**For the other side:** nothing is shared by default. Choose **Ask every time** or **Allow** for a tool, then permit it for a guest in its settings. A guest can share tools with the host in the same way. The tool always runs on its owner's computer, and the owner can withdraw it at any time. Only share tools you trust with someone else's input: a file or shell tool acts with your rights. Images and other binary results are not transferred.

`llamashare-cli mcp servers.json` starts the servers in a configuration file and lists their tools. OAuth sign-in and the old HTTP+SSE transport are not supported.

## Over the internet

**The easiest way:** click **Start** next to **Internet sharing** in the host view. The app starts the signaling service and a Cloudflare Quick Tunnel and shares the selected model. If `cloudflared` is missing, the app downloads it once and checks Cloudflare's signature. One tunnel serves all guests. It stays open without guests and only ends when you stop it or close the app. `Start internet sharing.cmd` does the same through a console window. No account is needed. Starting takes between 10 seconds and a little over a minute, because Cloudflare does not make a new address available everywhere at once; the app waits until it works reliably. After many starts in a short time, Cloudflare refuses new tunnels for up to an hour. The public address changes with every start and is part of the invitation link. If the tunnel is restarted, connected guests learn the new address over their existing connection; guests that are offline at that moment need a new invitation. According to Cloudflare, Quick Tunnels are meant for testing and have no uptime guarantee. A permanent address requires a Cloudflare account with a domain.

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
- To return, a guest gets an access of its own (256 random bits) over the encrypted connection, replaced with every reconnect. The signaling service only knows a hash of a value derived from it and cannot use it to impersonate anyone. The llama.cpp key is never used for this.
- The MCP endpoint and the local API only listen on 127.0.0.1, require a token and reject requests from web pages. Other devices only see names, descriptions and schemas of approved tools, never commands, paths, addresses or credentials.
- The host can technically read the guest's prompts, file contents and tool results, because inference runs there.
- On Windows the app stores API keys, passwords and the secrets of MCP servers encrypted with DPAPI. Exported MCP configurations do not contain them. On Linux and macOS it does not store them, they have to be entered again after a restart.

## Structure

| Folder | Contents |
| --- | --- |
| `src/core` | Protocol, WebRTC, host bridge, scheduling, local HTTP server, sessions |
| `src/core/mcp` | MCP client, endpoint for agents, sharing with the other side |
| `src/core/transfer` | File transfer |
| `src/app` | Qt user interface |
| `src/signaling` | Signaling service |
| `src/cli` | Command line |
| `guest` | Start script for Pi on the guest |
| `tests` | Unit tests, end-to-end tests with real WebRTC and TURN, UI tests |

## License

[MIT](LICENSE). The libraries used are listed in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
