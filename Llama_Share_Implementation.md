# Llama Share – llama.cpp over WebRTC for Pi and Oh My Pi

## Goal

With **Llama Share**, a host shares an already loaded llama.cpp model by invitation. The guest connects with their desktop client and integrates the model into Pi or Oh My Pi (OMP) through a local OpenAI-compatible API. The app connects to the existing `llama-server`, so a custom build can be used as well, provided it supports the required endpoints. Inference runs on the host. The coding agent runs file and shell tools on the guest's side. The prompt, the project context sent along with it and the tool results are processed on the host. [ggml-org, llama.cpp Server](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md) · [Pi, Command Line](https://docs.pi.dev/latest/cli)

## Mandatory technology stack

**Programming language: C++20.** Host and client are two modes of the same native Qt 6 desktop app. The separate signaling service is also implemented in C++20.

| Component | Requirement |
| --- | --- |
| Host and client | C++20 for application logic and network code. Qt 6 for the desktop interface. |
| WebRTC DataChannel | `libdatachannel` as the C++ library for both modes. [Paul-Louis Ageneau, libdatachannel](https://github.com/paullouisageneau/libdatachannel) |
| Signaling service | Separate C++20 program with Qt WebSockets for the WSS connections. |
| Build system | CMake. Set C++20 as the minimum standard in all targets and mark it as required. |

Port, target address and STUN/TURN configuration remain adjustable. Before integrating into the AutoTuner, verify the data path with your existing llama.cpp build.

## Design references

The ZIP **Llama_Share_Designreferenzen.zip** contains this specification and the following three PNGs. In this repository the images are in the `references/` folder next to the Markdown file. The mockups show the original German labels.

| Reference | Use |
| --- | --- |
| [Llama_Share_Overview.png](references/Llama_Share_Overview.png) | Combined mockup of both windows in the connected state |
| [Llama_Share_Host.png](references/Llama_Share_Host.png) | Detail for server address, model selection, invitation and guest management |
| [Llama_Share_Client.png](references/Llama_Share_Client.png) | Detail for connection status, local API address and Pi/OMP configuration |

![Llama Share with the host window on the left and the client window on the right](references/Llama_Share_Overview.png)

The reference defines the layout. In the app, model name, guest name, addresses, ports and utilization come from the configuration or runtime state. `127.0.0.1:8080` and `127.0.0.1:8787` are examples.

## User interface

| Area | Host | Client |
| --- | --- | --- |
| Getting started | Enter the server address, test the connection, select a loaded model and start sharing | Open or paste an invitation and start the connection |
| Active session | Copy the invitation link, see and disconnect the connected guest, see running and waiting requests | See the model and connection status, see and copy the local API address |
| Agent | Show which model is shared | Tabs for **Pi** and **Oh My Pi** with a copy function for the matching provider entry |
| End | Stop sharing, revoke the session's invitations and cancel request processing | End the connection and the local API |
| Status | Server unreachable, sharing active, guest connected, sharing stopped | Connecting, direct via WebRTC, via TURN, disconnected, invitation invalid or expired |

The model dropdown uses the IDs from `GET /v1/models`. With a single-model server the list may contain only one entry. The local API address shows the port that is actually bound. If a freely selectable port is already in use, the client reports the conflict and lets the user choose another port. [ggml-org, Model Info API](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md#get-v1models-openai-compatible-model-info-api)

## Architecture

| Component | Task |
| --- | --- |
| Host mode | Checks the locally configured `llama-server`, manages the share and passes on permitted API requests |
| Client mode | Provides the HTTP API on `127.0.0.1`, translates HTTP into WebRTC messages and reconstructs the response for the agent |
| Signaling service | Relays session joins, SDP offer and answer, and ICE candidates over WSS |
| WebRTC DataChannel | Carries requests, response data, errors and cancellations between the apps |
| Cloudflare STUN/TURN | STUN helps establish the direct connection. With TURN configured, ICE can choose a relay path if needed |

```mermaid
flowchart TD
    A["Pi / OMP"]
    C["Client with local HTTP API"]
    H["Llama Share Host"]
    L["llama-server on the host"]
    S["Signaling over WSS"]
    A <-->|"HTTP / SSE"| C
    C <-->|"WebRTC DataChannel"| H
    H <-->|"HTTP / SSE"| L
    C -.-> S
    H -.-> S
```

STUN entry point `stun:stun.cloudflare.com:3478`. TURN is optional via Cloudflare Realtime with short-lived credentials issued by the backend service. STUN and TURN do not replace the signaling service. The signaling service processes session and connection data. Model requests travel over the DTLS-protected DataChannel, even when it is connected via TURN. Derive the status from the selected ICE path and show "Via TURN" when a relay candidate is used. [Cloudflare, TURN Service](https://developers.cloudflare.com/realtime/turn/) · [Cloudflare, Generate Credentials](https://developers.cloudflare.com/realtime/turn/generate-credentials/) · [MDN, Signaling and Video Calling](https://developer.mozilla.org/en-US/docs/Web/API/WebRTC_API/Signaling_and_video_calling) · [MDN, Using WebRTC Data Channels](https://developer.mozilla.org/en-US/docs/Web/API/WebRTC_API/Using_data_channels)

## HTTP API and streaming

| Route | Behavior |
| --- | --- |
| `GET /v1/models` | Returns the model ID shared by the host |
| `POST /v1/chat/completions` | Forwards text requests for the shared model, supports JSON and, with `stream: true`, SSE |
| Other methods or paths | Returns an HTTP error. The host accepts only the permitted methods and routes |

The guest app writes the status code, `Content-Type` and response data to the agent. In streaming mode it forwards SSE continuously, including `tool_calls` and the upstream server's end marker. If the connection is interrupted during a stream, it ends the open HTTP response and shows the connection error. Running generations are not repeated automatically after an interruption. [ggml-org, llama.cpp Server](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md)

A reliable, ordered DataChannel is sufficient for the first version. The message format gets a protocol version, a request ID and distinct types for request, response head, response chunk, completion, error and cancellation. Split large text contexts and responses into bounded chunks. Throttle refilling when the send buffer is full, and abort with a clear error when inputs are too large. When the agent closes its HTTP request, the client sends the cancellation with the same request ID. The host removes the request from the queue or closes the running upstream request, and checks with the specific build whether the slot becomes free. [MDN, Using WebRTC Data Channels](https://developer.mozilla.org/en-US/docs/Web/API/WebRTC_API/Using_data_channels)

### Pi and Oh My Pi

| Agent | Default file | Provider fields |
| --- | --- | --- |
| Pi | `~/.pi/agent/models.json` | `baseUrl` set to the local `/v1` address, `api: openai-completions`, model ID and local authentication |
| Oh My Pi | `~/.omp/agent/models.yml` | `baseUrl` set to the same local `/v1` address, `api: openai-completions`, model ID and local authentication |

The copy function generates a provider entry with the actual URL, the model ID and the context and output limits set on the host. Generate a value for the local HTTP API token for each client session. The texts for Pi and OMP should refer to the matching environment variable and configure sending the bearer header. The function copies the entry without overwriting existing provider files. Test tool calls with the specific model and the tool-capable chat template. For upstream llama.cpp, `--jinja` is the documented way. [Pi, Models Configuration](https://docs.pi.dev/latest/models-configuration) · [can1357, OMP Model and Provider Configuration](https://github.com/can1357/oh-my-pi/blob/main/docs/models.md) · [ggml-org, llama.cpp Server](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md)

## Invitations and sharing limits

- The host generates a random, time-limited one-time link. WSS signaling checks the session role and the invitation token and exchanges connection data only with the assigned participants. Once accepted, the invitation is used up. Stopping the share revokes open invitations and existing peer sessions.
- Bind llama.cpp and the local guest API to loopback. The host bridge forwards only to the local address configured by the host. Ignore target addresses or redirects supplied by the guest. Check the bearer token and HTTP Host on the guest side and avoid granting browser CORS access. Use the llama.cpp key only in the host app.
- Allow text and tool calls in the first release. Image, audio and file references, remote URLs as media sources and server-internal extension parameters only become part of the API after a review of their own. The host limits request size, queue and output. Prompts, tool arguments, invitations and credentials do not belong in the standard log.
- With `--parallel 1`, start with one shared model and one active guest request. Buffer further requests up to a limit. Report a full queue with `429`. The host sees the requests managed by the bridge. [ggml-org, llama.cpp Server](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md)

## Implementation and acceptance

| Stage | Acceptance criterion |
| --- | --- |
| 1. Local bridge | `/v1/models` returns the correct model ID. Chat works as JSON and SSE. Pi and OMP can select the model with the generated provider entries. |
| 2. WebRTC and invitation | Two computers on different internet connections find each other via WSS and ICE. The guest streams a response. The host sees the guest and can disconnect them. |
| 3. TURN and error cases | Force a relay path and check the status "Via TURN". Test an expired invitation and one that has already been used. |
| 4. Agent behavior | Have the agent read a local test file on the guest. Check a long prompt, streamed tool calls and cancellation mid-stream. The next request can start afterwards. |
| 5. Sharing limits | Reject other routes, a different model and requests without a valid token. Stop sharing during one active and one waiting request. Both requests must be resolved. |

**First working version:** Windows, one host session with one guest, one model, a direct WebRTC connection with optional TURN fallback, and provider configuration for Pi and OMP.
