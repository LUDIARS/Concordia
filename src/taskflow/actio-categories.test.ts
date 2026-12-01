import { expect, it, vi } from "vitest";
import { listActioCategories } from "./actio-categories.js";
import { LOCAL_ACTIO_ACCESS } from "./actio-projects.js";

it("reads the Actio local category catalog and rejects a malformed response", async () => {
  const request = vi.fn().mockResolvedValueOnce({ items: ["運用", "A / B"] }).mockResolvedValueOnce({ categories: [] });
  await expect(listActioCategories({ request })).resolves.toEqual(["運用", "A / B"]);
  expect(request).toHaveBeenCalledWith(LOCAL_ACTIO_ACCESS, "GET", "/api/tasks/categories");
  await expect(listActioCategories({ request })).rejects.toThrow("Invalid Actio category list response");
});
