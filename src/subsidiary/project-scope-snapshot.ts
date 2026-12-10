/**
 * 子会社 Bot の担当プロジェクトの写し (spec/design/db-port.md §9)。
 *
 * Bot の起動範囲・掲載範囲の判定は同期で答えるので、 DB の口で読んだ一覧を写しに持ち、
 * 決まった間隔で読み直す。 WebUI での変更は次の読み直しで反映される (再起動は要らない)。
 *
 * SRP: 1 つの子会社の担当プロジェクトの写しと、 その読み直しだけ。
 */
import { orderedRefresh, startSnapshotRefresh } from "../db/port/ordered-snapshot.js";

/** 担当プロジェクトの読み直しの間隔。 */
export const SUBSIDIARY_PROJECT_SCOPE_REFRESH_MS = 15_000;

export class SubsidiaryProjectScopeSnapshot {
  private projects: readonly string[] = [];
  /** 一覧を読み直す (後から始めた読み直しの結果だけが残る)。 */
  readonly refresh: () => Promise<void>;

  constructor(load: () => Promise<readonly string[]>) {
    this.refresh = orderedRefresh(load, (projects) => { this.projects = projects; });
  }

  /** 写しの今の一覧。 最初の読み直しの前は空 (= どこも担当しない)。 */
  current(): readonly string[] {
    return this.projects;
  }

  /** 定期の読み直しを始める。 返す関数で止める (走っている回を待つ)。 */
  startRefresh(warn: (message: string) => void, intervalMs = SUBSIDIARY_PROJECT_SCOPE_REFRESH_MS): () => Promise<void> {
    return startSnapshotRefresh(this.refresh, intervalMs, warn);
  }
}
