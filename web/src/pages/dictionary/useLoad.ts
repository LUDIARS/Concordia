import { useCallback, useEffect, useRef, useState } from "react";
import { dictionaryError } from "./dictionary-api.js";

/** `key` が変わるか `reload` で読み直す。遅れて届いた前の答えは捨てる。 */
export function useLoad<T>(read: () => Promise<T>, key: string): { data: T | null; error: string | null; loading: boolean; reload: () => void } {
  const [state, setState] = useState<{ key: string; data: T | null; error: string | null }>({ key, data: null, error: null });
  const [loading, setLoading] = useState(true);
  const readRef = useRef(read);
  readRef.current = read;
  const latest = useRef(0);
  const reload = useCallback(() => {
    const mine = ++latest.current;
    setLoading(true);
    readRef.current()
      .then((data) => { if (mine === latest.current) setState({ key, data, error: null }); })
      .catch((error: unknown) => { if (mine === latest.current) setState((current) => ({ key, data: current.key === key ? current.data : null, error: dictionaryError(error) })); })
      .finally(() => { if (mine === latest.current) setLoading(false); });
  }, [key]);
  useEffect(() => {
    reload();
    return () => { latest.current += 1; };
  }, [reload]);
  const shown = state.key === key ? state : { data: null, error: null };
  return { data: shown.data, error: shown.error, loading, reload };
}
