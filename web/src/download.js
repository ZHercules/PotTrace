// Some network paths interrupt a single large response. Request bounded ranges
// of immutable models and retry only the failing part. The caller verifies the
// SHA-256 of the entire asset before passing any bytes to a Worker.
export async function download(url, options, size, progress = () => {}, request = fetch) {
  const chunk = 2 * 1024 * 1024;
  async function read(start) {
    const end = Math.min(size, start+chunk)-1;
    for (let attempt=0; ; attempt++) {
      options.signal?.throwIfAborted();
      try {
        const response = await request(url, {
          ...options, headers:{Range:"bytes="+start+"-"+end}
        });
        if (response.status === 200 || response.status === 206) {
          const bytes = new Uint8Array(await response.arrayBuffer());
          if (response.status === 200 && bytes.length === size) return bytes;
          if (response.status === 206 && bytes.length === end-start+1) return bytes;
          throw new Error("Model size mismatch");
        }
        if (response.status < 500 && response.status !== 408) throw new Error("Model unavailable");
        throw new TypeError("Temporary server failure");
      } catch (error) {
        if (attempt >= 2 || options.signal?.aborted || !(error instanceof TypeError)) throw error;
        await new Promise(resolve=>setTimeout(resolve, 350*(attempt+1)));
      }
    }
  }

  // Check whether the server supports Range before starting concurrent requests.
  const first = await read(0);
  progress(first.length);
  if (first.length === size) return first.buffer;
  const data = new Uint8Array(size);
  data.set(first);
  let next = first.length;
  async function receive() {
    while (next < size) {
      const offset = next;
      next += chunk;
      const part = await read(offset);
      if (part.length === size) throw new Error("Range support changed");
      data.set(part,offset);
      progress(part.length);
    }
  }
  await Promise.all([receive(),receive(),receive()]);
  return data.buffer;
}
