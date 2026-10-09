import { existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { assemblePdf, cmdId, EXE, runStandalone, tmpPath } from "./util.ts";
import { findCanvas, launchSumatra, sendCommand, waitForFrame } from "./win-automation.ts";
import {
  captureWindowPixels,
  captureWindowToPng,
  enumChildWindows,
  enumWindows,
  findChildWindow,
  findTopWindow,
  getClassName,
  getClientRect,
  getControlText,
  getWindowText,
  getWindowPid,
  isWindowEnabled,
  isWindowVisible,
  MK_LBUTTON,
  packCoords,
  postMessage,
  repaintWindow,
  sendMessage,
  typeControlText,
  sleep,
  VK_ESCAPE,
  WM_CLOSE,
  WM_COMMAND,
  WM_KEYDOWN,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_MOUSEMOVE,
} from "./winapi.ts";

const BM_CLICK = 0x00f5;

async function until<T>(label: string, check: () => T, timeout = 15000): Promise<NonNullable<T>> {
  const end = Date.now() + timeout;
  while (Date.now() < end) {
    const result = check();
    if (result) return result as NonNullable<T>;
    await sleep(80);
  }
  throw new Error(`problem-sheet: timed out: ${label}`);
}

function button(parent: number, label: string): number {
  let result = 0;
  enumChildWindows(parent, (hwnd) => {
    if (getClassName(hwnd) === "Button" && getWindowText(hwnd) === label && isWindowVisible(hwnd)) {
      result = hwnd;
      return false;
    }
    return true;
  });
  return result;
}

async function click(parent: number, label: string): Promise<void> {
  const control = await until(label, () => button(parent, label));
  if (!isWindowEnabled(control)) throw new Error(`Disabled button: ${label}`);
  postMessage(control, BM_CLICK, 0, 0);
  await until("button processed", () => {
    sendMessage(parent, 0, 0, 0);
    return true;
  });
}

function drag(hwnd: number, x1: number, y1: number, x2: number, y2: number): void {
  sendMessage(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, packCoords(x1, y1));
  sendMessage(hwnd, WM_MOUSEMOVE, MK_LBUTTON, packCoords(x2, y2));
  sendMessage(hwnd, WM_LBUTTONUP, 0, packCoords(x2, y2));
}

function selectionBounds(sheet: number) {
  const p = captureWindowPixels(sheet)!;
  let left = p.w,
    top = p.h,
    right = 0,
    bottom = 0;
  for (let y = 110; y < p.h - 60; y++) {
    for (let x = 0; x < p.w; x++) {
      const i = (y * p.w + x) * 4;
      if (Math.abs(p.data[i] - 75) > 4 || Math.abs(p.data[i + 1] - 115) > 4 || Math.abs(p.data[i + 2] - 20) > 4)
        continue;
      left = Math.min(left, x);
      top = Math.min(top, y);
      right = Math.max(right, x);
      bottom = Math.max(bottom, y);
    }
  }
  if (right <= left) throw new Error("No selected image outline");
  return { left, top, right, bottom, width: right - left, height: bottom - top };
}

function resizeAndDrag(sheet: number) {
  const r = selectionBounds(sheet);
  const x = Math.round((r.left + r.right) / 2),
    y = Math.round((r.top + r.bottom) / 2);
  sendMessage(sheet, WM_LBUTTONDOWN, MK_LBUTTON, packCoords(x, y));
  const start = performance.now();
  for (let i = 0; i < 60; i++) {
    sendMessage(sheet, WM_MOUSEMOVE, MK_LBUTTON, packCoords(x + (i % 10), y));
    repaintWindow(sheet);
  }
  console.log(`sheet drag: ${((performance.now() - start) / 60).toFixed(2)} ms/frame (60 forced repaints)`);
  sendMessage(sheet, WM_LBUTTONUP, 0, packCoords(x, y));
  const before = selectionBounds(sheet);
  drag(sheet, before.right - 3, before.bottom - 3, before.right - 65, before.bottom - 28);
  repaintWindow(sheet);
  const after = selectionBounds(sheet);
  if (after.width > before.width - 30) throw new Error("Corner drag did not resize the capture");
  if (Math.abs(after.width / after.height - before.width / before.height) > 0.1)
    throw new Error("Corner resize changed the image aspect ratio");
  drag(sheet, after.right - 3, after.bottom - 3, before.right - 3, before.bottom - 3);
  repaintWindow(sheet);
}

function sheetToolbarButtons(toolbar: number) {
  const pixels = captureWindowPixels(toolbar);
  if (!pixels) throw new Error("Cannot read toolbar pixels");
  const { w, h, data } = pixels;
  const dark = (x: number, y: number) => {
    const i = (y * w + x) * 4;
    return data[i] < 100 && data[i + 1] < 100 && data[i + 2] < 100;
  };
  const buttons: { x: number; y: number }[] = [];
  for (let y = 1; y < h - 15; y++) {
    for (let x = Math.floor(w / 2); x < w - 40; x++) {
      if (!dark(x, y)) continue;
      let right = x;
      while (right + 1 < w && dark(right + 1, y)) right++;
      if (right - x < 40) continue;
      let bottom = y;
      while (bottom + 1 < h && dark(x, bottom + 1) && dark(right, bottom + 1)) bottom++;
      if (bottom - y >= 15) buttons.push({ x: Math.round((x + right) / 2), y: Math.round((y + bottom) / 2) });
      x = right;
    }
  }
  if (buttons.length !== 4) throw new Error(`Expected four visibly bordered sheet buttons, got ${buttons.length}`);
  return buttons;
}

function fixture(): string {
  const streams = ["1 0 0", "0 0 1"].map(
    (color, i) => `${color} rg 60 570 450 150 re f\n0 0 0 rg BT /F1 24 Tf 80 640 Td (Problem ${i + 1}) Tj ET`,
  );
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
    ...[6, 7].map(
      (content) =>
        `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >> /Contents ${content} 0 R >>`,
    ),
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
    ...streams.map((s) => `<< /Length ${s.length} >>\nstream\n${s}\nendstream`),
  ]);
}

function paperBounds(canvas: number, channel: "red" | "blue") {
  const pixels = captureWindowPixels(canvas);
  if (!pixels) return null;
  const { w, h, data } = pixels;
  const y = Math.floor(h * 0.55);
  let left = w;
  let right = 0;
  let colored = 0;
  for (let x = 0; x < w; x++) {
    const i = (y * w + x) * 4;
    if (data[i] > 250 && data[i + 1] > 250 && data[i + 2] > 250) {
      left = Math.min(left, x);
      right = x;
    }
  }
  for (let i = 0; i < data.length; i += 4) {
    if (data[i + (channel === "blue" ? 0 : 2)] > 220 && data[i + 1] < 50 && data[i + (channel === "blue" ? 2 : 0)] < 50)
      colored++;
  }
  if (colored < 500 || right - left < 100) return null;
  return { left, width: right - left, height: ((right - left) * 792) / 612 };
}

function aligned(sheet: number, axis: "horizontal" | "vertical"): boolean {
  const pixels = captureWindowPixels(sheet);
  if (!pixels) return false;
  const boxes = [0, 2].map((channel) => {
    let left = pixels.w,
      top = pixels.h,
      right = -1,
      bottom = -1;
    for (let y = 0; y < pixels.h; y++) {
      for (let x = 0; x < pixels.w; x++) {
        const i = (y * pixels.w + x) * 4;
        if (pixels.data[i + channel] < 220 || pixels.data[i + 1] > 50 || pixels.data[i + 2 - channel] > 50) continue;
        left = Math.min(left, x);
        top = Math.min(top, y);
        right = Math.max(right, x);
        bottom = Math.max(bottom, y);
      }
    }
    return { left, top, right, bottom };
  });
  const [blue, red] = boxes;
  if (boxes.some((b) => b.right <= b.left || b.bottom <= b.top)) return false;
  return axis === "horizontal"
    ? Math.abs(red.top - blue.top) <= 2 && red.right < blue.left
    : Math.abs(red.left - blue.left) <= 2 && red.bottom < blue.top;
}

export async function testit(): Promise<void> {
  const dir = tmpPath("problem-sheet");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const source = join(dir, "source.pdf");
  const output = join(dir, "sheet.pdf");
  writeFileSync(source, fixture(), "latin1");
  writeFileSync(
    join(dir, "SumatraPDF-settings.txt"),
    [
      "UiLanguage = kr",
      "ShowMenubar = true",
      "CheckForUpdates = false",
      "Theme = Light",
      "DocumentColorsFollowTheme = off",
      "OriginalDocumentColors = true",
      "FixedPageUI [",
      "TextColor = #ffffff",
      "BackgroundColor = #093b22",
      "Grayscale = true",
      "WindowBgCol = #223344",
      "]",
      "",
    ].join("\n"),
  );
  const proc = launchSumatra(["-appdata", dir, "-view", "single page", "-zoom", "fit page", source]);
  try {
    const frame = await waitForFrame(proc.pid!);
    if (!frame) throw new Error("No PDF window");
    const canvas = findCanvas(frame);
    await until("source render", () => paperBounds(canvas, "red"));
    captureWindowToPng(frame, join(dir, "source.png"));
    const toolbar = findChildWindow(frame, "SUMATRA_VIRT_TOOLBAR");
    const [captureButton, sheetButton] = sheetToolbarButtons(toolbar);
    const clickToolbar = (p: { x: number; y: number }) => {
      const current = findChildWindow(frame, "SUMATRA_VIRT_TOOLBAR");
      postMessage(current, WM_LBUTTONDOWN, MK_LBUTTON, packCoords(p.x, p.y));
      postMessage(current, WM_LBUTTONUP, 0, packCoords(p.x, p.y));
    };
    const originalButton = sheetToolbarButtons(toolbar)[2];
    clickToolbar(originalButton);
    await until("configured colors restored", () => {
      const p = captureWindowPixels(canvas)!;
      const i = (Math.floor(p.h * 0.55) * p.w + Math.floor(p.w / 2)) * 4;
      return p.data[i] < 100 && p.data[i + 1] < 100 && p.data[i + 2] < 100;
    });
    clickToolbar(sheetToolbarButtons(findChildWindow(frame, "SUMATRA_VIRT_TOOLBAR"))[2]);
    await until("original color restored despite grayscale", () => paperBounds(canvas, "red"));
    const fontBefore = captureWindowPixels(findChildWindow(frame, "SUMATRA_VIRT_TOOLBAR"))!;
    sendCommand(frame, cmdId("CmdTogglePretendard"));
    await until("UI font changed", () => {
      const p = captureWindowPixels(findChildWindow(frame, "SUMATRA_VIRT_TOOLBAR"));
      if (!p || p.data.length !== fontBefore.data.length) return false;
      let changed = 0;
      for (let i = 0; i < p.data.length; i += 4) if (p.data[i] !== fontBefore.data[i]) changed++;
      return changed > 100;
    });
    captureWindowToPng(frame, join(dir, "system-font.png"));
    sendCommand(frame, cmdId("CmdTogglePretendard"));
    await until("Pretendard restored", () => {
      const p = captureWindowPixels(findChildWindow(frame, "SUMATRA_VIRT_TOOLBAR"));
      return p && Buffer.from(p.data).equals(Buffer.from(fontBefore.data));
    });
    clickToolbar(sheetButton);
    const emptySheet = await until("sheet toolbar click", () => findTopWindow(proc.pid!, "EduToolProblemSheet"));
    await click(emptySheet, "원본 PDF로");
    await until("source after sheet button", () => isWindowEnabled(frame));
    clickToolbar(captureButton);
    let overlay = await until("capture overlay", () => findChildWindow(canvas, "EduToolProblemCapture"));
    drag(overlay, 150, 150, 151, 151);
    if (isWindowVisible(emptySheet)) throw new Error("Tiny drag created a clip");
    postMessage(overlay, WM_KEYDOWN, VK_ESCAPE, 0);
    await until("capture cancelled", () => !findChildWindow(canvas, "EduToolProblemCapture"));

    async function capture(channel: "red" | "blue", count: number) {
      const paper = await until("PDF page color", () => paperBounds(canvas, channel));
      sendCommand(frame, cmdId("CmdCaptureProblem"));
      overlay = await until("capture overlay", () => findChildWindow(canvas, "EduToolProblemCapture"));
      // Reverse drag also has to normalize the crop rectangle.
      drag(
        overlay,
        Math.round(paper.left + paper.width * 0.9),
        Math.round(paper.height * 0.32),
        Math.round(paper.left + paper.width * 0.07),
        Math.round(paper.height * 0.07),
      );
      const sheet = await until("A4 editor", () => {
        const hwnd = findTopWindow(proc.pid!, "EduToolProblemSheet");
        return hwnd && isWindowVisible(hwnd) && getWindowText(hwnd).includes(`캡처 ${count}`) ? hwnd : 0;
      });
      if (isWindowEnabled(frame)) throw new Error("Source window is enabled during placement");
      return sheet;
    }

    async function drop(sheet: number) {
      const r = getClientRect(sheet);
      drag(
        sheet,
        Math.round(r.right / 2),
        Math.round(r.bottom * 0.3),
        Math.round(r.right / 2),
        Math.round(r.bottom * 0.4),
      );
      await until("placement confirmation", () => button(sheet, "O 고정"));
    }

    async function confirm(sheet: number) {
      await click(sheet, "O 고정");
      await until("back to source", () => !isWindowVisible(sheet) && isWindowEnabled(frame));
    }

    let sheet = await capture("red", 1);
    await drop(sheet);
    resizeAndDrag(sheet);
    await click(sheet, "X 재배치");
    await until("reposition", () => !button(sheet, "O 고정"));
    await drop(sheet);
    captureWindowToPng(sheet, join(dir, "pending.png"));
    await confirm(sheet);

    sendCommand(frame, cmdId("CmdGoToNextPage"));
    await until("second PDF page", () => paperBounds(canvas, "blue"));
    sheet = await capture("blue", 2);
    await drop(sheet);
    await confirm(sheet);
    sendCommand(frame, cmdId("CmdProblemSheet"));
    await until("reopen sheet", () => isWindowVisible(sheet));
    await click(sheet, "모두 선택");
    await click(sheet, "세로 정렬");
    await until("vertical alignment", () => aligned(sheet, "vertical"));
    captureWindowToPng(sheet, join(dir, "vertical.png"));
    for (let i = 0; i < 7; i++) await click(sheet, "작게 −");
    await click(sheet, "가로 정렬");
    await until("horizontal alignment", () => aligned(sheet, "horizontal"));
    captureWindowToPng(sheet, join(dir, "horizontal.png"));
    await click(sheet, "원본 PDF로");
    await until("source restored", () => isWindowEnabled(frame));

    sendCommand(frame, cmdId("CmdZoomFitWidthAndContinuous"));
    sheet = await capture("blue", 3);
    await click(sheet, "+ 페이지 추가");
    await until("second A4 page", () => getWindowText(sheet).includes("2 / 2"));
    await drop(sheet);
    await confirm(sheet);
    sendCommand(frame, cmdId("CmdProblemSheet"));
    await until("reopen sheet", () => isWindowVisible(sheet));
    await click(sheet, "이전");
    await until("first A4 page", () => getWindowText(sheet).includes("1 / 2"));

    const save = await until("save button", () => button(sheet, "PDF 저장"));
    postMessage(save, BM_CLICK, 0, 0);
    const dialog = await until("save dialog", () => {
      let found = 0;
      enumWindows((hwnd) => {
        if (getWindowPid(hwnd) === proc.pid && getClassName(hwnd) === "#32770" && isWindowVisible(hwnd)) found = hwnd;
        return true;
      });
      return found;
    });
    captureWindowToPng(dialog, join(dir, "save-dialog.png"));
    const filename = await until("filename edit", () => {
      let found = 0;
      enumChildWindows(dialog, (hwnd) => {
        if (getClassName(hwnd) === "Edit" && isWindowVisible(hwnd) && getControlText(hwnd).includes("EduTool_"))
          found = hwnd;
        return true;
      });
      return found;
    });
    typeControlText(filename, output);
    if (getControlText(filename) !== output) throw new Error("File dialog filename did not update");
    let saveFile = 0;
    enumChildWindows(dialog, (hwnd) => {
      const text = getControlText(hwnd);
      if (getClassName(hwnd) === "Button" && isWindowVisible(hwnd) && /저장|Save/.test(text)) saveFile = hwnd;
      return true;
    });
    if (!saveFile) throw new Error("No file dialog Save button");
    postMessage(saveFile, BM_CLICK, 0, 0);
    try {
      await until("PDF saved", () => existsSync(output) && !getWindowText(sheet).endsWith("*"), 30000);
    } catch (error) {
      enumWindows((hwnd) => {
        if (getWindowPid(hwnd) === proc.pid && isWindowVisible(hwnd)) {
          console.log("remaining window:", getClassName(hwnd), getWindowText(hwnd));
          if (getClassName(hwnd) === "#32770") {
            captureWindowToPng(hwnd, join(dir, "save-result.png"));
            enumChildWindows(hwnd, (child) => {
              if (isWindowVisible(child)) console.log(getClassName(child), getControlText(child));
              return true;
            });
          }
        }
        return true;
      });
      throw error;
    }
    const original = readFileSync(source, "latin1");
    if (original !== fixture()) throw new Error("Source PDF was modified");
    const runTool = (...args: string[]) => {
      const r = Bun.spawnSync([EXE, "show", output, ...args]);
      if (r.exitCode !== 0) throw new Error(r.stderr.toString());
      return r.stdout.toString();
    };
    if (runTool("pages").match(/page \d+ = /g)?.length !== 2) throw new Error("Expected two output pages");
    for (const page of [1, 2]) {
      const box =
        runTool(`pages/${page}/MediaBox`)
          .match(/[\d.]+/g)
          ?.map(Number) ?? [];
      if (box.length !== 4 || Math.abs(box[2] - 595.2756) > 0.02 || Math.abs(box[3] - 841.8898) > 0.02) {
        throw new Error(`Wrong A4 size: ${box}`);
      }
      const content = runTool(`pages/${page}/Contents`);
      const expected = page === 1 ? 2 : 1;
      if (content.match(/\/\S+ Do/g)?.length !== expected)
        throw new Error(`Wrong image count on page ${page}: ${content}`);
      writeFileSync(join(dir, `page-${page}-content.txt`), content);
    }
    await click(sheet, "원본 PDF로");
    postMessage(frame, WM_CLOSE, 0, 0);
    await until("clean exit", () => proc.exitCode !== null);
    console.log(`problem-sheet: capture, O/X, page navigation, alignment, two-page A4 export passed (${output})`);
  } finally {
    if (proc.exitCode === null) proc.kill();
    await proc.exited;
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
