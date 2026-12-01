import { z } from "zod";
import { LOCAL_ACTIO_ACCESS } from "./actio-projects.js";
import type { ActioTransport } from "./actio-transport.js";

const Categories = z.object({ items: z.array(z.string().min(1)) });

export async function listActioCategories(transport: Pick<ActioTransport, "request">): Promise<string[]> {
  const result = Categories.safeParse(await transport.request(LOCAL_ACTIO_ACCESS, "GET", "/api/tasks/categories"));
  if (!result.success) throw new Error("Invalid Actio category list response");
  return result.data.items;
}
