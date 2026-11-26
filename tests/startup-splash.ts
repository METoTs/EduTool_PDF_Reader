import { mkdirSync, readFileSync, writeFileSync, existsSync } from "node:fs";
import { join } from "node:path";
import { runStandalone, tmpPath } from "./util.ts";
import { killAndWait, launchSumatra } from "./win-automation.ts";
import {
  captureWindowToPng,
  enumWindows,
  getClassName,
  getWindowPid,
  getWindowRect,
  getWindowLong,
  getWindowAlpha,
  getWorkArea,
  isWindowVisible,
  isWindowEnabled,
  setProcessDpiAware,
  sleep,
  GWL_EXSTYLE,
  isZoomed,
  sendMessage,
  WM_SYSCOMMAND,
} from "./winapi.ts";

const WS_EX_TOOLWINDOW = 0x80;
const WS_EX_NOACTIVATE = 0x08000000;
const WS_EX_LAYERED = 0x80000;
const SC_MAXIMIZE = 0xf030;
const SC_RESTORE = 0xf120;

async function checkLaunch(dir: string, name: string, args: string[], expected: boolean) {
  const log = join(dir, `${name}.txt`);
  writeFileSync(log, "");
  const work = getWorkArea();
  const proc = launchSumatra([
    "-appdata",
    dir,
    "-log-to-file",
    log,
    "-window-pos",
    `1000x760@${work.left + 30}x${work.top + 30}`,
    ...args,
  ]);
  let completed = false;
  let frame = 0,
    seen = false,
    lastAlpha = 255,
    fades = 0,
    screenshot = false;
  try {
    const deadline = Date.now() + 15000;
    while (Date.now() < deadline) {
      let splash = 0;
      enumWindows((hwnd) => {
        if (getWindowPid(hwnd) !== proc.pid) return true;
        const cls = getClassName(hwnd);
        if (cls === "EduToolStartupSplash" && isWindowVisible(hwnd)) splash = hwnd;
        if (cls === "SUMATRA_PDF_FRAME") frame = hwnd;
        return true;
      });
      if (splash) {
        seen = true;
        if (!expected) throw new Error(`${name}: unexpected splash`);
        const r = getWindowRect(splash);
        if (
          Math.abs(r.left + r.right - work.left - work.right) > 2 ||
          Math.abs(r.top + r.bottom - work.top - work.bottom) > 2
        ) {
          throw new Error(`Splash not centered: ${JSON.stringify({ r, work })}`);
        }
        const style = getWindowLong(splash, GWL_EXSTYLE);
        if (!(style & WS_EX_TOOLWINDOW) || !(style & WS_EX_NOACTIVATE))
          throw new Error("Splash steals activation/taskbar");
        const alpha = getWindowAlpha(splash);
        if (alpha !== null && alpha < lastAlpha) fades++;
        if (alpha !== null && alpha > lastAlpha) throw new Error("Fade reversed");
        if (alpha !== null) lastAlpha = alpha;
        if (!screenshot && alpha === 255) {
          captureWindowToPng(splash, join(dir, `${name}.png`));
          screenshot = true;
        }
      }
      const ready = frame && isWindowVisible(frame) && !(getWindowLong(frame, GWL_EXSTYLE) & WS_EX_LAYERED);
      const text = existsSync(log) ? readFileSync(log, "utf8") : "";
      if (ready && !splash && (!expected || text.includes("StartupSplash: ready, fading"))) {
        completed = true;
        break;
      }
      await sleep(8);
    }
    const text = readFileSync(log, "utf8");
    if (!completed) throw new Error(`${name}: startup did not finish`);
    if (expected && text.includes("animate=1") && fades === 0) throw new Error(`${name}: no fade observed`);
    if (
      expected &&
      (!seen || !text.includes("StartupSplash: shown") || !text.includes("StartupSplash: ready, fading"))
    ) {
      throw new Error(`${name}: missing startup transition`);
    }
    if (!expected && text.includes("StartupSplash: shown")) throw new Error(`${name}: splash should be skipped`);
    if (
      !frame ||
      !isWindowVisible(frame) ||
      !isWindowEnabled(frame) ||
      getWindowLong(frame, GWL_EXSTYLE) & WS_EX_LAYERED
    ) {
      throw new Error(`${name}: main window did not become usable`);
    }
    // The opacity handoff must leave ordinary maximize/restore behavior intact.
    sendMessage(frame, WM_SYSCOMMAND, SC_MAXIMIZE, 0);
    await sleep(80);
    if (!isZoomed(frame)) throw new Error("Maximize failed after splash");
    sendMessage(frame, WM_SYSCOMMAND, SC_RESTORE, 0);
    await sleep(80);
    if (isZoomed(frame)) throw new Error("Restore failed after splash");
    captureWindowToPng(frame, join(dir, `${name}-main.png`));
    console.log(`${name}: splash=${seen}, fade samples=${fades}, main ready`);
  } finally {
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  setProcessDpiAware();
  const dir = tmpPath("startup-splash");
  mkdirSync(dir, { recursive: true });
  writeFileSync(
    join(dir, "SumatraPDF-settings.txt"),
    "UiLanguage = kr\nTheme = Light\nCheckForUpdates = false\nRestoreSession = false\n",
  );
  await checkLaunch(dir, "home", [], true);
  await checkLaunch(dir, "document", [join(process.cwd(), "tests/issue-1189.pdf")], true);
  await checkLaunch(dir, "silent", ["-silent"], false);
}

if (import.meta.main) await runStandalone(testit);
