/**
 * 観測の保管庫の人単位の書き出し・削除 (`/v1/privacy`、 spec/data/log-retention.md §8.2)。
 *
 * 人が書くのは質問への回答だけ (Discord の返信か `/回答` の本文)。 回答者の Discord ID で引く。 発言 ID は
 * 持たないので、 Discord の発言削除には追随できない (期限で消える)。
 *
 * SRP: 回答の書き出しと消去の SQL だけ。 状態の書き換えは redaction.ts。
 */

import { queryOne } from "../db/port/db-port.js";
import { dialectOf, type SqlDialect } from "../db/port/dialect.js";
import type { DbPort } from "../db/port/types.js";
import { eraseObservationAnswer } from "./redaction.js";
import type { ObservationState } from "./state.js";

interface AnswerRow { target: string; attempt: string; state: string }

export interface ObservationAnswerExport {
  target: string;
  attempt: string;
  question: string;
  answer: string;
  answered_at: number;
}

function byAuthor(dialect: SqlDialect): string {
  return `SELECT target, attempt, state FROM observation_runs
  WHERE ${dialect.jsonText("state", "$.question.answer.authorId")} = ? ORDER BY updated_at`;
}

export class ObservationPersonalDataRepo {
  constructor(private readonly db: DbPort) {}

  async exportAnswers(discordUserId: string): Promise<ObservationAnswerExport[]> {
    const rows = await this.db.query<AnswerRow>(byAuthor(dialectOf(this.db)), [discordUserId]);
    return rows.flatMap((row) => {
      const state = JSON.parse(row.state) as ObservationState;
      const answer = state.question?.answer;
      return answer && answer.authorId === discordUserId
        ? [{ target: row.target, attempt: row.attempt, question: state.question!.text, answer: answer.text, answered_at: answer.receivedAt }]
        : [];
    });
  }

  /** その人の回答の本文と回答者を落とす。 何度呼んでも同じ (2 回目は 0 件)。 */
  async eraseAnswers(discordUserId: string): Promise<number> {
    const rows = await this.db.query<AnswerRow>(byAuthor(dialectOf(this.db)), [discordUserId]);
    let erased = 0;
    for (const row of rows) {
      erased += await this.db.transaction(async (tx) => {
        const current = await queryOne<{ state: string }>(tx, "SELECT state FROM observation_runs WHERE target = ? AND attempt = ?",
          [row.target, row.attempt]);
        const next = current ? eraseObservationAnswer(JSON.parse(current.state) as ObservationState, discordUserId) : null;
        if (!next) return 0;
        await tx.exec("UPDATE observation_runs SET state = ? WHERE target = ? AND attempt = ?",
          [JSON.stringify(next), row.target, row.attempt]);
        return 1;
      }, { mode: "write" });
    }
    return erased;
  }
}
