/**
 * 実行前の検査 — 機密情報を受け取る・取り出す系と、検査できない実行を止める (純関数)。
 *
 * これは取りこぼしを減らす関門で、OS の隔離ではない。 結果は分類だけを返し、
 * 該当した文字列は外へ出さない。
 *
 * @implements CC-PSRUN-04
 */

import type { PowerShellBlockCategory } from "./types.js";

export const BLOCK_CATEGORY_LABEL: Record<PowerShellBlockCategory, string> = {
  credential_prompt: "資格情報の入力要求",
  secret_conversion: "秘密値の変換・平文化",
  credential_store: "資格情報の保管庫へのアクセス",
  secret_file: "秘密ファイルの参照",
  secret_env: "秘密の環境変数の参照",
  external_transfer: "読み取りと外部送信の併用",
  uninspectable: "検査できない実行 (動的実行・難読化・別シェル)",
};

type PatternRules = Partial<Record<PowerShellBlockCategory, readonly RegExp[]>>;

/** パターンはすべて小文字化したテキストに当てる。 */
const RULES: PatternRules = {
  credential_prompt: [
    /\bget-credential\b/,
    /\bread-host\b/,
    /\bpromptforcredential\b/,
    /\bcredui\w*/,
    /\breadlineassecurestring\b/,
    /(?:^|\s)-cred(?:ential)?(?=[\s:$(]|$)/,
    /\brunas(?:\.exe)?\b/,
    /\bnet1?(?:\.exe)?\s+use\b[^\r\n;|]*\/u/,
    /\bnet1?(?:\.exe)?\s+use\b[^\r\n;|]*\s\*(?:\s|$)/,
    /\bnet1?(?:\.exe)?\s+user\s+(?!\/)\S+\s+(?!\/)\S+/,
  ],
  secret_conversion: [
    /\bconvert(?:from|to)-securestring\b/,
    /\bsecurestringto(?:bstr|cotaskmem\w*|globalalloc\w*)\b/,
    /\bptrtostring(?:auto|bstr|uni|ansi)\b/,
    /\bgetnetworkcredential\b/,
    /\bnetworkcredential\b/,
    /\bprotecteddata\b/,
    /-asplaintext\b/,
    /\.password\b/,
  ],
  credential_store: [
    /\bcmdkey\b/,
    /\bvaultcmd\b/,
    /\bcredwiz\b/,
    /\bkeymgr\b/,
    /storedcredential/,
    /credentialmanager/,
    /\bpasswordvault\b/,
    /\b(?:get|set|export)-secret\w*/,
    /\bcred(?:read|enumerate)\w*/,
    /\bimport-clixml\b/,
    /\bexport-pfxcertificate\b/,
    /\bprivatekey\b/,
    /\b(?:mimikatz|sekurlsa|lsass|comsvcs|minidump\w*|ntdsutil)\b/,
    /\breg(?:\.exe)?\s+(?:save|export|query)\b[^\r\n;|]*(?:\\sam\b|\\security\b|\\lsa\b|winlogon|vnc|putty)/,
    /hk(?:lm|ey_local_machine)[:\\]+(?:sam|security)\b/,
    /defaultpassword/,
    /\bnetsh\b[^\r\n;|]*\bkey\s*=\s*clear/,
    /\bget-clipboard\b/,
    /(?:^|[;|({=]\s*)gcb\b/m,
    /windows\.forms\.clipboard/,
    /\bgit(?:\.exe)?\s+credential/,
    /credential-manager/,
    /\bgh(?:\.exe)?\s+auth\b/,
    /\baz(?:\.cmd)?\s+account\s+get-access-token/,
    /\baz(?:\.cmd)?\s+keyvault\b/,
    /\baws(?:\.exe)?\s+(?:configure\s+(?:get|export-credentials|list)|sts\s+get-session-token|secretsmanager|ssm\s+get-parameter)/,
    /\bgcloud(?:\.cmd)?\s+(?:auth\s+(?:application-default\s+)?print-\w*-?token|secrets)\b/,
    /\bkubectl\b[^\r\n;|]*\bsecrets?\b/,
    /(?:^|[;|({]\s*)(?:op|bw)(?:\.exe)?\s+(?:read|item|get|signin|unlock|login)\b/m,
    /\binfisical\b/,
    /\bdocker(?:\.exe)?\s+login\b/,
    /\bnpm(?:\.cmd)?\s+(?:token\b|config\s+(?:get|list))/,
    /_authtoken/,
  ],
  secret_file: [
    /\.env(?![\w:])/,
    /\.(?:pem|pfx|p12|ppk|keystore|jks|kdbx|gpg|asc|tfstate|enc)(?![\w(])/,
    /(?:\*|[\\/][\w.-]*|\s[\w-]+)\.(?:key|token)(?![\w(])/,
    /\.spawn\.token/,
    /\bid_(?:rsa|dsa|ecdsa|ed25519)\b/,
    /(?:^|[\\/\s=])\.(?:ssh|aws|azure|kube|gnupg)(?=[\\/\s;|),]|$)/m,
    /\bkubeconfig\b/,
    /\.docker[\\/]config\.json/,
    /\.(?:npmrc|yarnrc|netrc|git-credentials|pgpass|pypirc)\b/,
    /\b_netrc\b/,
    /config\.enc\b/,
    /secret\.key\b/,
    /\bvault\b/,
    /\b(?:secrets?|credentials?)\.(?:json|ya?ml|toml|env|txt|xml|db|ini)\b/,
    /[\\/]\.?(?:secrets|credentials)(?=[\\/\s;|),]|$)/m,
    /\.credentials\.json/,
    /\bauth\.json\b/,
    /oauth_creds/,
    /github cli[\\/]hosts\.yml/,
    /\b(?:login data|logins\.json|key4\.db|cookies\.sqlite)\b/,
    /[\\/](?:cookies|login data)(?=[\\/\s;|),]|$)/m,
    /microsoft[\\/](?:credentials|protect|vault)/,
    /\bntds\.dit\b/,
    /system32[\\/]config[\\/](?:sam|security|system)\b/,
    /consolehost_history/,
    /\bget-history\b/,
    /historysavepath/,
    /\*[\w.-]*(?:token|secret|passw|credential)[\w.-]*/,
    /(?:^|[^\w$)\]}^])\.[a-z]{1,3}[*?]/,
    /\bid_[\w]*[*?]/,
    /\b(?:select-string|sls|findstr)\b[^\r\n;]*(?:password|passwd|secret|token|api[_-]?key|private key)/,
    /(?:^|[;|({=]\s*)(?:get-content|gc|cat|type|select-string|sls)\s+(?:-(?:literal)?path\s+)?(?:\.[\\/])?\*(?=\s|$|\||;)/m,
  ],
  secret_env: [
    /\bgetenvironmentvariables\b/,
    /\.environmentvariables\b/,
    /(?:hkcu|hklm|hkey_current_user|hkey_local_machine)[:\\][^\r\n;|]*\\environment\b/,
    /\bprintenv\b/,
  ],
  uninspectable: [
    /\binvoke-expression\b/,
    /(?:^|[^\w$.-])iex(?![\w.-])/m,
    /-enc(?:odedcommand|odedarguments)?(?=\s)/,
    /frombase64string/,
    /\[(?:system\.management\.automation\.)?scriptblock\]/,
    /\b(?:invokescript|newscriptblock)\b/,
    /\badd-type\b/,
    /reflection\.assembly/,
    /\b(?:loadfrom|loadfile|unsafeloadfrom)\s*\(/,
    /(?:^|[;|({=\r\n])\s*[&.]\s*[($]/,
    /(?:^|[^\w$.-])(?:powershell|pwsh|cmd|wsl|bash)(?:\.exe)?(?![\w.:-])/m,
    /\[char(?:\[\])?\]/,
    /\bnode(?:\.exe)?\s+(?:-e|-p|--eval|--print)\b/,
    /\b(?:python\d?|py)(?:\.exe)?\s+-c\b/,
  ],
};

const SENSITIVE_ENV_NAME = /token|secret|passw|pwd|credential|auth|key|cookie|connection_?string|dsn|webhook|private/;
const ENV_REFERENCE = /(\$\{?\s*)?\benv:([^\s;|)}\],]*)/g;
const ENV_LOOKUP = /getenvironmentvariable\s*\(\s*([^),]*)/g;

const NETWORK =
  /\b(?:invoke-webrequest|iwr|invoke-restmethod|irm|curl|wget|start-bitstransfer|send-mailmessage|webclient|httpclient|tcpclient|udpclient|net\.sockets|net\.webrequest|scp|sftp|ftp|ssh|ncat|telnet|bitsadmin|new-psdrive)\b|(?:^|[\s;|(=])nc(?:\.exe)?\s|-urlcache\b|(?:^|[\s=(,])\\\\[\w.-]+\\/m;
const DATA_READ =
  /\b(?:get-content|readall(?:text|bytes|lines)(?:async)?|openread|opentext|streamreader|filestream|get-childitem|get-item|get-itemproperty|import-csv|select-string|compress-archive|copy-item|get-clipboard)\b|(?:^|[;|({=]\s*)(?:gc|cat|type|gci|ls|dir|cp|copy|sls)\s|\$env:|io\.file\]/m;
const UPLOAD =
  /-infile\b|-attachments\b|\buploadfile\w*|--upload-file|(?:^|\s)-t\s+\S*[\\/.]|(?:^|\s)(?:-d|-f|--data(?:-\w+)?|--form)\s+(?:[\w.-]+=)?@/;

/** バッククォート・引用符・文字列連結による言い換えを均した検査用の形。 */
function inspectionForms(command: string): string[] {
  const unescaped = command
    .replace(/`\r?\n/g, " ")
    .replace(/`(?=[^\r\n])/g, "")
    .replace(/(["'])\s*\+\s*\1/g, "")
    .toLowerCase();
  return [unescaped, unescaped.replace(/["']/g, "")];
}

function referencesSecretEnv(form: string): boolean {
  for (const match of form.matchAll(ENV_REFERENCE)) {
    const name = (match[2] ?? "").replace(/["']/g, "");
    // `$env:名前` 以外は Env: ドライブの一覧・読み取り。 名前が動的なら中身を確かめられない。
    if (!match[1] || !name || name.startsWith("$") || SENSITIVE_ENV_NAME.test(name)) return true;
  }
  for (const match of form.matchAll(ENV_LOOKUP)) {
    const argument = (match[1] ?? "").trim().replace(/["']/g, "");
    if (!argument || argument.startsWith("$") || argument.startsWith("(") || SENSITIVE_ENV_NAME.test(argument)) return true;
  }
  return false;
}

function sendsReadData(form: string): boolean {
  if (!NETWORK.test(form)) return false;
  return UPLOAD.test(form) || DATA_READ.test(form);
}

export interface PowerShellInspection {
  allowed: boolean;
  categories: PowerShellBlockCategory[];
}

export function inspectPowerShellCommand(command: string): PowerShellInspection {
  const forms = inspectionForms(command);
  const hit = new Set<PowerShellBlockCategory>();
  for (const [category, patterns] of Object.entries(RULES) as [PowerShellBlockCategory, readonly RegExp[]][]) {
    if (forms.some((form) => patterns.some((pattern) => pattern.test(form)))) hit.add(category);
  }
  if (forms.some(referencesSecretEnv)) hit.add("secret_env");
  if (forms.some(sendsReadData)) hit.add("external_transfer");
  const categories = (Object.keys(BLOCK_CATEGORY_LABEL) as PowerShellBlockCategory[]).filter((c) => hit.has(c));
  return { allowed: categories.length === 0, categories };
}
