import css from "@eslint/css";
import js from "@eslint/js";
import { defineConfig } from "eslint/config";

export default defineConfig([
  {
    files: ["**/*.{js,jsx,jxa}"],
    extends: [js.configs.recommended],
  },
  {
    files: ["widgets/**/*.{js,jsx}"],
    languageOptions: {
      globals: { window: "readonly" },
      parserOptions: { ecmaFeatures: { jsx: true } },
    },
  },
  {
    files: ["**/*.jxa"],
    languageOptions: {
      sourceType: "script",
      globals: { ObjC: "readonly", $: "readonly" },
    },
  },
  {
    files: ["**/*.css"],
    language: "css/css",
    plugins: { css },
    extends: ["css/recommended"],
  },
]);
