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
  getClassName,
  getClientRect,
  getControlText,
  getWindowText,
  getWindowLong,
  getWindowPid,
  getParentWindow,
  getWindowRect,
  moveWindow,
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
const GWL_ID = -12;
const OPEN_FILE_NAME_CONTROL = 1148;
const SAVE_FILE_NAME_CONTROL = 1001;
enum DialogAnswer {
  Ok = 1,
  Cancel = 2,
  Discard = 7,
}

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

function checkWorkspace(frame: number, canvas: number, sheet: number): void {
  const source = getWindowRect(canvas),
    target = getWindowRect(sheet);
  if (!isWindowVisible(canvas) || !isWindowVisible(sheet) || source.right >= target.left) {
    throw new Error("PDF and worksheet must remain visible side by side");
  }
  const parents = [getParentWindow(sheet), sheet];
  for (const parent of parents) {
    const bounds = getWindowRect(parent);
    const buttons: ReturnType<typeof getWindowRect>[] = [];
    enumChildWindows(parent, (hwnd) => {
      if (getParentWindow(hwnd) !== parent || getClassName(hwnd) !== "Button" || !isWindowVisible(hwnd)) return true;
      const r = getWindowRect(hwnd);
      if (r.left < bounds.left || r.top < bounds.top || r.right > bounds.right || r.bottom > bounds.bottom)
        throw new Error(`Button outside workspace: ${getWindowText(hwnd)}`);
      if (buttons.some((b) => r.left < b.right && r.right > b.left && r.top < b.bottom && r.bottom > b.top)) {
        captureWindowToPng(frame, tmpPath("problem-sheet/layout-failure.png"));
        throw new Error(`Workspace buttons overlap: ${getWindowText(hwnd)} ${JSON.stringify({ r, bounds, buttons })}`);
      }
      buttons.push(r);
      return true;
    });
  }
  if (!isWindowEnabled(frame)) throw new Error("Workspace made the frame modal");
}

function selectionBounds(sheet: number) {
  const p = captureWindowPixels(sheet)!;
  const origin = getWindowRect(sheet);
  const controls: ReturnType<typeof getWindowRect>[] = [];
  enumChildWindows(sheet, (hwnd) => {
    if (isWindowVisible(hwnd)) controls.push(getWindowRect(hwnd));
    return true;
  });
  let left = p.w,
    top = p.h,
    right = 0,
    bottom = 0;
  for (let y = 110; y < p.h - 60; y++) {
    for (let x = 0; x < p.w; x++) {
      const i = (y * p.w + x) * 4;
      if (Math.abs(p.data[i] - 222) > 4 || Math.abs(p.data[i + 1] - 88) > 4 || Math.abs(p.data[i + 2] - 105) > 4)
        continue;
      if (
        controls.some(
          (r) =>
            x + origin.left >= r.left &&
            x + origin.left < r.right &&
            y + origin.top >= r.top &&
            y + origin.top < r.bottom,
        )
      )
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
  let top = h;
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
  const center = Math.floor((left + right) / 2);
  for (let row = 0; row < h; row++) {
    const i = (row * w + center) * 4;
    if (data[i] > 250 && data[i + 1] > 250 && data[i + 2] > 250) {
      top = row;
      break;
    }
  }
  if (colored < 500 || right - left < 100) return null;
  return { left, top, width: right - left, height: ((right - left) * 792) / 612 };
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

function dialogFor(pid: number, title: string): number {
  let result = 0;
  enumWindows((hwnd) => {
    if (
      getWindowPid(hwnd) === pid &&
      getClassName(hwnd) === "#32770" &&
      isWindowVisible(hwnd) &&
      getWindowText(hwnd) === title
    )
      result = hwnd;
    return true;
  });
  return result;
}

async function projectFile(sheet: number, pid: number, action: "save" | "open", path: string) {
  const label = action === "save" ? "프로젝트 저장" : "불러오기";
  const control = await until(`${label} button ready`, () => {
    const hwnd = button(getParentWindow(sheet), label);
    return hwnd && isWindowEnabled(hwnd) ? hwnd : 0;
  });
  postMessage(control, BM_CLICK, 0, 0);
  const dialog = await until(label, () =>
    dialogFor(pid, action === "save" ? "문제지 프로젝트 저장" : "문제지 프로젝트 열기"),
  );
  const edit = await until("project filename input", () => {
    let found = 0;
    enumChildWindows(dialog, (hwnd) => {
      const filenameId = action === "save" ? SAVE_FILE_NAME_CONTROL : OPEN_FILE_NAME_CONTROL;
      if (getClassName(hwnd) === "Edit" && isWindowVisible(hwnd) && getWindowLong(hwnd, GWL_ID) === filenameId) {
        found = hwnd;
      }
      return true;
    });
    return found;
  });
  typeControlText(edit, path);
  if (getControlText(edit) !== path) throw new Error("Project filename did not update");
  let accept = 0;
  enumChildWindows(dialog, (hwnd) => {
    if (
      getClassName(hwnd) === "Button" &&
      isWindowVisible(hwnd) &&
      (action === "save" ? /저장|Save/ : /열기|Open/).test(getControlText(hwnd))
    )
      accept = hwnd;
    return true;
  });
  if (!accept) throw new Error("Project file dialog has no accept button");
  postMessage(accept, BM_CLICK, 0, 0);
  await until("file dialog closed", () => !isWindowVisible(dialog));
}

async function messageAnswer(pid: number, id: DialogAnswer) {
  const dialog = await until("project message", () => dialogFor(pid, "EduTool_PDF"));
  const answer = await until(`message button ${id}`, () => {
    let found = 0;
    enumChildWindows(dialog, (hwnd) => {
      const controlId = getWindowLong(hwnd, GWL_ID);
      const matches = controlId === id || (id === DialogAnswer.Ok && controlId === DialogAnswer.Cancel);
      if (getClassName(hwnd) === "Button" && matches && isWindowVisible(hwnd)) found = hwnd;
      return true;
    });
    return found;
  });
  postMessage(answer, BM_CLICK, 0, 0);
  await until("message closed", () => !isWindowVisible(dialog));
}

async function savedProject(sheet: number, path: string) {
  await until("project saved", () => existsSync(path) && !getWindowText(sheet).endsWith("*"), 30000);
  return readFileSync(path);
}

async function checkProject(sheet: number, pid: number, dir: string): Promise<Buffer> {
  const path = join(dir, "문제지.edusheet");
  await projectFile(sheet, pid, "save", path);
  const original = await savedProject(sheet, path);
  if (
    original.subarray(0, 12).toString() !== "EduToolSheet" ||
    original.readUInt32LE(12) !== 1 ||
    original.readUInt32LE(16) !== 2 ||
    original.readUInt32LE(20) !== 0 ||
    original.readUInt32LE(24) !== 3
  ) {
    throw new Error("Project did not preserve version, pages, current page and capture count");
  }
  let offset = 28;
  for (const page of [0, 0, 1]) {
    if (original.readUInt32LE(offset) !== page) throw new Error("Wrong capture page");
    const size = original.readUInt32LE(offset + 20);
    if (!original.subarray(offset + 24, offset + 32).equals(Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]))) {
      throw new Error("Project must embed lossless PNG captures");
    }
    offset += 24 + size;
  }
  if (offset !== original.length) throw new Error("Unexpected project payload");

  await click(sheet, "모두 선택");
  await click(sheet, "삭제");
  await until("captures deleted", () => getWindowText(sheet).includes("캡처 1") && getWindowText(sheet).endsWith("*"));
  const changedTitle = getWindowText(sheet);
  await projectFile(sheet, pid, "open", path);
  await messageAnswer(pid, DialogAnswer.Cancel);
  if (getWindowText(sheet) !== changedTitle) {
    throw new Error(`Cancelled open changed project: ${changedTitle} -> ${getWindowText(sheet)}`);
  }
  await projectFile(sheet, pid, "open", path);
  await messageAnswer(pid, DialogAnswer.Discard);
  await until("project restored", () => getWindowText(sheet).includes("캡처 3") && !getWindowText(sheet).endsWith("*"));
  await until("restored capture positions and colors", () => aligned(sheet, "horizontal"));

  const invalid: Buffer[] = [original.subarray(0, 8), original.subarray(0, original.length - 1)];
  for (const [at, value] of [
    [12, 99],
    [16, 201],
    [28, 2],
    [48, 0xffffffff],
  ] as const) {
    const data = Buffer.from(original);
    data.writeUInt32LE(value, at);
    invalid.push(data);
  }
  const nan = Buffer.from(original);
  nan.writeFloatLE(NaN, 32);
  invalid.push(nan);
  const huge = Buffer.from(original);
  huge.writeUInt32BE(0x7fffffff, 68); // First PNG's IHDR width, before any pixel allocation.
  invalid.push(huge);
  const title = getWindowText(sheet);
  for (const [i, data] of invalid.entries()) {
    const bad = join(dir, `invalid-${i}.edusheet`);
    writeFileSync(bad, data);
    await projectFile(sheet, pid, "open", bad);
    await messageAnswer(pid, DialogAnswer.Ok);
    if (getWindowText(sheet) !== title || !aligned(sheet, "horizontal")) {
      throw new Error(`Invalid project ${i} replaced the current layout`);
    }
  }
  const copy = join(dir, "roundtrip.edusheet");
  await projectFile(sheet, pid, "save", copy);
  if (!(await savedProject(sheet, copy)).equals(original))
    throw new Error("Project roundtrip changed captures or geometry");
  return original;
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
    moveWindow(frame, 30, 30, 1280, 950);
    const canvas = findCanvas(frame);
    const workspace = await until("paper workspace", () => findChildWindow(frame, "EduToolPaperWorkspace"));
    await until("source render", () => paperBounds(canvas, "red"));
    captureWindowToPng(frame, join(dir, "source.png"));
    if (!button(workspace, "PDF 보기") || !button(workspace, "문제지 만들기"))
      throw new Error("Missing workspace mode buttons");
    if (isWindowVisible(findChildWindow(frame, "SUMATRA_VIRT_TOOLBAR")))
      throw new Error("Legacy toolbar overlaps workspace");
    const readerWidth = getClientRect(canvas).right;
    sendCommand(frame, cmdId("CmdOriginalDocumentColors"));
    await until("configured colors restored", () => {
      const p = captureWindowPixels(canvas)!;
      const i = (Math.floor(p.h * 0.55) * p.w + Math.floor(p.w / 2)) * 4;
      return p.data[i] < 100 && p.data[i + 1] < 100 && p.data[i + 2] < 100;
    });
    sendCommand(frame, cmdId("CmdOriginalDocumentColors"));
    await until("original color restored despite grayscale", () => paperBounds(canvas, "red"));
    const fontBefore = captureWindowPixels(workspace)!;
    sendCommand(frame, cmdId("CmdTogglePretendard"));
    await until("UI font changed", () => {
      const p = captureWindowPixels(workspace);
      if (!p || p.data.length !== fontBefore.data.length) return false;
      let changed = 0;
      for (let i = 0; i < p.data.length; i += 4) if (p.data[i] !== fontBefore.data[i]) changed++;
      return changed > 100;
    });
    captureWindowToPng(frame, join(dir, "system-font.png"));
    sendCommand(frame, cmdId("CmdTogglePretendard"));
    await until("Pretendard restored", () => {
      const p = captureWindowPixels(workspace);
      return p && Buffer.from(p.data).equals(Buffer.from(fontBefore.data));
    });
    await click(workspace, "문제지 만들기");
    const emptySheet = await until("embedded editor", () => findChildWindow(workspace, "EduToolProblemSheet"));
    await until("dual layout", () => {
      const sourceRect = getWindowRect(canvas),
        sheetRect = getWindowRect(emptySheet);
      return (
        sourceRect.right < sheetRect.left &&
        getClientRect(canvas).right < readerWidth * 0.7 &&
        isWindowVisible(emptySheet)
      );
    });
    if (!isWindowEnabled(frame)) throw new Error("Dual workspace disabled the PDF window");
    checkWorkspace(frame, canvas, emptySheet);
    captureWindowToPng(frame, join(dir, "dual.png"));
    await click(workspace, "PDF 보기");
    await until("reader restored", () => !isWindowVisible(emptySheet) && getClientRect(canvas).right === readerWidth);
    await click(workspace, "문제지 만들기");
    await until("dual source render", () => isWindowVisible(emptySheet) && paperBounds(canvas, "red"));
    await click(workspace, "문제 담기");
    let overlay = await until("capture overlay", () => findChildWindow(canvas, "EduToolProblemCapture"));
    drag(overlay, 150, 150, 151, 151);
    if (!getWindowText(emptySheet).includes("캡처 0")) throw new Error("Tiny drag created a clip");
    postMessage(overlay, WM_KEYDOWN, VK_ESCAPE, 0);
    await until("capture cancelled", () => !findChildWindow(canvas, "EduToolProblemCapture"));
    for (const width of [900, 760]) {
      moveWindow(frame, 30, 30, width, 850);
      await until("workspace resize", () => getClientRect(frame).right <= width);
      sendMessage(frame, 0, 0, 0);
      checkWorkspace(frame, canvas, emptySheet);
      captureWindowToPng(frame, join(dir, `dual-${width}.png`));
    }
    moveWindow(frame, 30, 30, 1280, 950);
    sendCommand(frame, cmdId("CmdToggleFullscreen"));
    await until("fullscreen hides workspace", () => !isWindowVisible(workspace) && isWindowVisible(canvas));
    sendCommand(frame, cmdId("CmdToggleFullscreen"));
    await until("fullscreen restores dual workspace", () => isWindowVisible(emptySheet));
    checkWorkspace(frame, canvas, emptySheet);
    const modeHeight = () => {
      const r = getWindowRect(button(workspace, "문제지 만들기"));
      return r.bottom - r.top;
    };
    const normalHeight = modeHeight();
    for (const scale of [1.25, 1.5, 0.75, 1]) {
      sendCommand(frame, cmdId("CmdDebugToggleDpiOverride"));
      await until(`workspace DPI ${scale}`, () => Math.abs(modeHeight() - normalHeight * scale) <= 2);
      checkWorkspace(frame, canvas, emptySheet);
      captureWindowToPng(frame, join(dir, `dpi-${scale}.png`));
    }
    sendCommand(frame, cmdId("CmdToggleLightDarkTheme"));
    await until("dark workspace", () => {
      const p = captureWindowPixels(workspace)!;
      return p.data[0] < 70 && p.data[1] < 70 && p.data[2] < 70;
    });
    captureWindowToPng(frame, join(dir, "dark.png"));
    sendCommand(frame, cmdId("CmdToggleLightDarkTheme"));
    await until("light workspace restored", () => captureWindowPixels(workspace)!.data[0] > 200);

    async function capture(channel: "red" | "blue", count: number) {
      const paper = await until("PDF page color", () => paperBounds(canvas, channel));
      sendCommand(frame, cmdId("CmdCaptureProblem"));
      overlay = await until("capture overlay", () => findChildWindow(canvas, "EduToolProblemCapture"));
      // Reverse drag also has to normalize the crop rectangle.
      drag(
        overlay,
        Math.round(paper.left + paper.width * 0.9),
        Math.round(paper.top + paper.height * 0.32),
        Math.round(paper.left + paper.width * 0.07),
        Math.round(paper.top + paper.height * 0.07),
      );
      const sheet = await until("A4 editor", () => {
        const hwnd = findChildWindow(workspace, "EduToolProblemSheet");
        return hwnd && isWindowVisible(hwnd) && getWindowText(hwnd).includes(`캡처 ${count}`) ? hwnd : 0;
      });
      if (!isWindowEnabled(frame)) throw new Error("Source window is disabled during placement");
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
      await until("placement confirmation", () => button(sheet, "배치 확정"));
    }

    async function confirm(sheet: number) {
      await click(sheet, "배치 확정");
      await until(
        "ready for next capture",
        () => !button(sheet, "배치 확정") && isWindowVisible(sheet) && isWindowEnabled(frame),
      );
    }

    let sheet = await capture("red", 1);
    await drop(sheet);
    resizeAndDrag(sheet);
    await click(sheet, "다시 배치");
    await until("reposition", () => !button(sheet, "배치 확정"));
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
    await click(workspace, "PDF 보기");
    await until("source restored", () => !isWindowVisible(sheet));
    await click(workspace, "문제지 만들기");
    await until("dual restored", () => isWindowVisible(sheet));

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

    const save = await until("save button", () => button(workspace, "PDF 내보내기"));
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
      await until("PDF saved", () => existsSync(output) && !isWindowVisible(dialog), 30000);
      if (!getWindowText(sheet).endsWith("*")) throw new Error("PDF export incorrectly marked the project as saved");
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
    const project = await checkProject(sheet, proc.pid!, dir);
    await click(workspace, "PDF 보기");
    postMessage(frame, WM_CLOSE, 0, 0);
    await until("clean exit", () => proc.exitCode !== null);

    rmSync(source);
    const reopened = launchSumatra(["-appdata", dir]);
    try {
      const freshFrame = await waitForFrame(reopened.pid!);
      moveWindow(freshFrame, 30, 30, 1280, 950);
      sendCommand(freshFrame, cmdId("CmdProblemSheet"));
      const freshSheet = await until("fresh sheet", () => findChildWindow(freshFrame, "EduToolProblemSheet"));
      const empty = join(dir, "empty.edusheet");
      await projectFile(freshSheet, reopened.pid!, "save", empty);
      const emptyData = await savedProject(freshSheet, empty);
      if (emptyData.length !== 28 || emptyData.readUInt32LE(24) !== 0) throw new Error("Empty project save failed");
      await projectFile(freshSheet, reopened.pid!, "open", join(dir, "문제지.edusheet"));
      await until("project restored without source PDF", () => getWindowText(freshSheet).includes("캡처 3"));
      await until("restarted project pixels", () => aligned(freshSheet, "horizontal"));
      await click(freshSheet, "다음");
      await until("restored second page", () => getWindowText(freshSheet).includes("2 / 2"));
      await click(freshSheet, "이전");
      const copy = join(dir, "restarted.edusheet");
      await projectFile(freshSheet, reopened.pid!, "save", copy);
      if (!(await savedProject(freshSheet, copy)).equals(project)) throw new Error("Restarted project differs");
      await click(getParentWindow(freshSheet), "PDF 보기");
      postMessage(freshFrame, WM_CLOSE, 0, 0);
      await until("restarted clean exit", () => reopened.exitCode !== null);
    } finally {
      if (reopened.exitCode === null) reopened.kill();
      await reopened.exited;
    }
    console.log(
      `problem-sheet: dual workspace, resize, DPI, theme, capture, placement, alignment and A4 export passed (${output})`,
    );
    console.log("problem-sheet: project roundtrip, invalid files, cancel, restart without source PDF passed");
  } finally {
    if (proc.exitCode === null) proc.kill();
    await proc.exited;
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
