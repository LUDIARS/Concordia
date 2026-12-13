/**
 * Excubitor のサービス一覧 (spec/feature/gen5-flow-status.md CC-GEN5-STATUS-04)。
 * 待つ上限は呼び手が渡したクライアントの timeout (bootstrap で 5 秒)。
 */
import type { ExcubitorClient } from "../../excubitor/client.js";
import type { Gen5ServiceSource } from "../application/ports.js";

export class ExcubitorGen5Services implements Gen5ServiceSource {
  constructor(private readonly client: Pick<ExcubitorClient, "listServices">) {}

  async services(): Promise<Array<{ code: string; name: string; state: string }>> {
    const services = await this.client.listServices();
    return services.map((service) => ({ code: service.code, name: service.name, state: String(service.state) }));
  }
}
