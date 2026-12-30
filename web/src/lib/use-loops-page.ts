import { useEffect, useState } from "react";

/**
 * ワークフローのループの画面 (/loops) があるか。
 * C++ 版が CONCORDIA_LOOPS=1 で動いているときだけある。無いときは、メニューに載せない。
 */
export function useLoopsPage(): boolean {
  const [available, setAvailable] = useState(false);
  useEffect(() => {
    const abort = new AbortController();
    fetch("/v1/loops?view=counts", { signal: abort.signal })
      .then((response) => setAvailable(response.ok && (response.headers.get("content-type") ?? "").includes("application/json")))
      .catch(() => { /* 読めなければ載せない */ });
    return () => abort.abort();
  }, []);
  return available;
}
