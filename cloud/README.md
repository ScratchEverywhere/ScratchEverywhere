# SE! Cloud
SE! Cloud is a PC-based headless cloud-gaming server for Scratch projects.
Each client gets an isolated runtime instance that streams graphics and sounds
and receives keyboard, mouse and controller input.

```
browser / Roku  <-- HTTP/WS/SSE -->  secloud-gateway  <-- stdio frames -->  scratch-cloud
```


## Getting Started
1. Build the node:
   ```sh
   cmake -S . -B build-cloud -G Ninja -DSE_CLOUD=ON -DCMAKE_BUILD_TYPE=Release
   cmake --build build-cloud -j"$(nproc)"
   ```

2. Start the gateway:
   ```sh
   cd cloud/gateway
   npm install
   SE_CLOUD_ALLOW_FILE_URLS=1 npm start
   ```
   Then visit `http://127.0.0.1:5300` and connect to a project.


## Protocol Documentation
* See [`docs/cloud-protocol.md`](../docs/cloud-protocol.md).


## Limitations
* Pen color sampling (`samplePenColor`) is unsupported, so pen-based color
  collision does not work.
* Scratch graphic effects on the web client are approximations.
