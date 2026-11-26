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
  MK_CONTROL,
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

async function checkSelectionTools(sheet: number, count: number): Promise<void> {
  await until(`selection tools for ${count} problems`, () => {
    for (const name of ["세로 정렬", "가로 정렬", "작게 −", "크게 +", "삭제"]) {
      const hwnd = button(sheet, name);
      const shouldShow = count > 0;
      if (!!hwnd !== shouldShow) return false;
      if (hwnd && isWindowEnabled(hwnd) !== (name.includes("정렬") ? count >= 2 : true)) return false;
    }
    return !!button(sheet, "모두 선택");
  });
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

function checkWorkspaceBounds(frame: number, canvas: number, sheet: number): void {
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

async function checkWorkspace(frame: number, canvas: number, sheet: number): Promise<void> {
  let lastError: unknown;
  try {
    await until("workspace controls settled", () => {
      try {
        checkWorkspaceBounds(frame, canvas, sheet);
        return true;
      } catch (error) {
        lastError = error;
        return false;
      }
    });
  } catch {
    throw lastError;
  }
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
      if (Math.abs(p.data[i] - 204) > 4 || Math.abs(p.data[i + 1] - 98) > 4 || Math.abs(p.data[i + 2] - 119) > 4)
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

async function projectFile(
  sheet: number,
  pid: number,
  action: "save" | "open",
  path: string,
  label = action === "save" ? "프로젝트 저장" : "불러오기",
  title = action === "save" ? "문제지 프로젝트 저장" : "문제지 프로젝트 열기",
) {
  const control = await until(`${label} button ready`, () => {
    const hwnd = button(getParentWindow(sheet), label);
    return hwnd && isWindowEnabled(hwnd) ? hwnd : 0;
  });
  postMessage(control, BM_CLICK, 0, 0);
  if (label === "PDF 내보내기") await selectSheetPages(pid);
  await fillPathDialog(pid, title, path, action);
}

async function selectSheetPages(pid: number) {
  const picker = await until("A4 page picker", () => dialogFor(pid, "저장할 문제지 선택"));
  postMessage(button(picker, "다음"), BM_CLICK, 0, 0);
}

async function fillPathDialog(pid: number, title: string, path: string, action: "save" | "open") {
  const dialog = await until(title, () => dialogFor(pid, title));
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
  const dialog = await until("project message", () => dialogFor(pid, "EduTool"));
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
  await checkSelectionTools(sheet, 0);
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
  await checkSelectionTools(sheet, 0);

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
  await projectFile(sheet, pid, "save", copy, "다른 이름으로 저장");
  if (!(await savedProject(sheet, copy)).equals(original))
    throw new Error("Project roundtrip changed captures or geometry");
  return original;
}

async function checkSheetEditing(sheet: number, pid: number, dir: string) {
  const wp = getParentWindow(sheet);
  const control = (parent: number, id: number) => {
    let found = 0;
    enumChildWindows(parent, (h) => {
      if (getWindowLong(h, GWL_ID) === id) found = h;
      return !found;
    });
    return found;
  };
  async function editWords(value: string, kind: number, expected?: string) {
    postMessage(button(sheet, "글·번호 편집"), BM_CLICK, 0, 0);
    const dialog = await until("text editor", () => dialogFor(pid, "A4 글·번호 편집"));
    const contents = control(dialog, 1109);
    if (expected && getControlText(contents) !== expected) throw new Error("Editable text was lost");
    sendMessage(control(dialog, 1108), 0x014e, kind, 0);
    sendMessage(control(dialog, 1111), 0x014e, 2, 0);
    typeControlText(control(dialog, 1110), "28");
    typeControlText(contents, value);
    postMessage(control(dialog, 1), BM_CLICK, 0, 0);
    await until("text applied", () => !isWindowVisible(dialog));
  }
  await editWords("첫 번째 수업", 0);
  await editWords("둘째 수업", 0, "첫 번째 수업");
  await click(sheet, "다음");
  await editWords("2번", 2);
  await click(sheet, "이전");
  const textProject = join(dir, "글과 번호.edusheet");
  await projectFile(sheet, pid, "save", textProject, "다른 이름으로 저장");
  const v2 = await savedProject(sheet, textProject);
  if (v2.readUInt32LE(12) !== 2 || !v2.includes(Buffer.from("둘째 수업")) || !v2.includes(Buffer.from("2번")))
    throw new Error("Missing text metadata");
  await projectFile(sheet, pid, "open", textProject);
  await until("text project restored", () => getWindowText(sheet).includes("캡처 3 · 글 2"));
  const pdf = join(dir, "글 출력.pdf");
  await projectFile(sheet, pid, "save", pdf, "PDF 내보내기", "A4 문제지 PDF 저장");
  await until("text PDF", () => existsSync(pdf));
  const ppm = join(dir, "sheet-text-%d.ppm");
  const render = Bun.spawnSync([EXE, "draw", "-r", "96", "-F", "ppm", "-o", ppm, pdf]);
  if (render.exitCode !== 0) throw new Error("Text PDF render failed");
  for (const page of [1, 2]) {
    const data = readFileSync(ppm.replace("%d", String(page)));
    const offset = data.indexOf("255\n") + 4;
    let ink = 0;
    for (let i = offset; i + 2 < data.length; i += 3)
      if (data[i] === 33 && data[i + 1] === 160 && data[i + 2] === 85) ink++;
    if (ink < 8) throw new Error("Rendered PDF text color missing on page " + page);
  }
  for (const [label, name] of [
    ["원본 추가", "원본A"],
    ["원본 추가", "원본B"],
    ["원본 교체", "원본C"],
  ]) {
    const path = join(dir, name + ".pdf");
    writeFileSync(path, name === "원본C" ? fixture().replace("1 0 0 rg", "0 0 1 rg") : fixture(), "latin1");
    await projectFile(sheet, pid, "open", path, label, label);
    await until(name, () => selectedSource(wp) === name + ".pdf");
    if (!getWindowText(sheet).includes("캡처 3 · 글 2")) throw new Error("Source switch discarded the layout");
  }
  function selectedSource(parent: number) {
    let value = "";
    enumChildWindows(parent, (h) => {
      if (getClassName(h) === "ComboBox" && isWindowVisible(h)) value = getControlText(h, 128);
      return !value;
    });
    return value;
  }
  const combined = join(dir, "여러 원본.edusheet");
  await projectFile(sheet, pid, "save", combined, "다른 이름으로 저장");
  const v3 = await savedProject(sheet, combined);
  if (
    v3.readUInt32LE(12) !== 3 ||
    !v3.includes(Buffer.from("원본A.pdf")) ||
    v3.includes(Buffer.from("원본B.pdf")) ||
    !v3.includes(Buffer.from("원본C.pdf"))
  )
    throw new Error("Wrong source list");
  await projectFile(sheet, pid, "open", combined);
  let box = 0;
  enumChildWindows(wp, (h) => {
    if (getClassName(h) === "ComboBox" && isWindowVisible(h)) box = h;
    return !box;
  });
  if (sendMessage(box, 0x0146, 0, 0) !== 2n) throw new Error("Source choices were lost");
  sendMessage(box, 0x014e, 0, 0);
  sendMessage(wp, WM_COMMAND, (9 << 16) | getWindowLong(box, GWL_ID), box);
  await until(
    "switch back to first PDF",
    () => selectedSource(wp) === "원본A.pdf" && getWindowText(sheet).includes("캡처 3 · 글 2"),
  );
  const frame = await waitForFrame(pid);
  if (!frame) throw new Error("No source frame");
  const canvas = findCanvas(frame);
  for (const [idx, channel] of (["red", "blue"] as const).entries()) {
    sendMessage(box, 0x014e, idx, 0);
    sendMessage(wp, WM_COMMAND, (9 << 16) | getWindowLong(box, GWL_ID), box);
    const region = await until("source " + channel, () => paperBounds(canvas, channel)).catch((err) => {
      captureWindowToPng(frame, join(dir, "source-switch-frame.png"));
      captureWindowToPng(canvas, join(dir, "source-switch-canvas.png"));
      throw new Error(
        err.message +
          "; selected=" +
          selectedSource(wp) +
          "; title=" +
          getWindowText(frame) +
          "; canvas=" +
          JSON.stringify(getClientRect(canvas)),
      );
    });
    sendCommand(frame, cmdId("CmdCaptureProblem"));
    const overlay = await until("source selection overlay", () => findChildWindow(canvas, "EduToolProblemCapture"));
    drag(
      overlay,
      Math.round(region.left + region.width * 0.1),
      Math.round(region.top + region.height * 0.1),
      Math.round(region.left + region.width * 0.7),
      Math.round(region.top + region.height * 0.7),
    );
    await until("new source clip", () => getWindowText(sheet).includes("캡처 " + (4 + idx)));
    const r = getClientRect(sheet);
    drag(
      sheet,
      Math.round(r.right / 2),
      Math.round(r.bottom * 0.38),
      Math.round(r.right / 2),
      Math.round(r.bottom * (0.45 + 0.1 * idx)),
    );
    await click(sheet, "배치 확정");
  }
  const final = join(dir, "원본 두 개로 만든 문제지.edusheet");
  await projectFile(sheet, pid, "save", final, "다른 이름으로 저장");
  const saved = await savedProject(sheet, final);
  if (saved.readUInt32LE(24) !== 7) throw new Error("Missing captures after switching PDFs");
  await click(sheet, "모두 선택");
  await click(sheet, "복제");
  await click(wp, "프로젝트 저장");
  await until(
    "save updates current project",
    () => readFileSync(final).readUInt32LE(24) > 7 && !getWindowText(sheet).endsWith("*"),
  );
  await checkComposition(wp, pid, dir);
  await checkSheetSubset(wp, pid, dir);
  await editWords("굵기 저장 확인", 1);
  await click(sheet, "굵게");
  await until("bold enabled", () => button(sheet, "굵게 ✓"));
  const styled = join(dir, "글 서식.edusheet");
  await projectFile(sheet, pid, "save", styled, "다른 이름으로 저장");
  const styledBytes = await savedProject(sheet, styled);
  if (styledBytes.readUInt32LE(12) !== 4) throw new Error("Custom bold style was lost");
  await projectFile(sheet, pid, "open", styled);
  const restored = join(dir, "글 서식 복원.edusheet");
  await projectFile(sheet, pid, "save", restored, "다른 이름으로 저장");
  if (!(await savedProject(sheet, restored)).equals(styledBytes)) throw new Error("Styles changed on project reopen");
}

async function checkSheetSubset(workspace: number, pid: number, dir: string) {
  postMessage(button(workspace, "PDF 내보내기"), BM_CLICK, 0, 0);
  const picker = await until("A4 page picker", () => dialogFor(pid, "저장할 문제지 선택"));
  await click(picker, "페이지 범위");
  typeControlText(findChildWindow(picker, "Edit"), "2");
  await click(picker, "각각 PDF로 저장");
  postMessage(button(picker, "다음"), BM_CLICK, 0, 0);
  const folder = await until("sheet folder", () => dialogFor(pid, "문제지 PDF 저장 폴더"));
  const dest = join(dir, "선택 문제지");
  mkdirSync(dest);
  let name = 0;
  enumChildWindows(folder, (h) => {
    if (getClassName(h) === "Edit" && isWindowVisible(h) && getWindowLong(h, GWL_ID) === 0x0480) name = h;
    return !name;
  });
  typeControlText(name, dest);
  postMessage(button(folder, "이 폴더에 저장"), BM_CLICK, 0, 0);
  const selected = join(dest, "문제지_001.pdf");
  await until("selected A4 page", () => existsSync(selected));
  const inspect = Bun.spawnSync([EXE, "show", selected, "pages"]).stdout.toString();
  if (inspect.match(/page \d+ = /g)?.length !== 1 || existsSync(join(dest, "문제지_002.pdf")))
    throw new Error("Separate export ignored the selected A4 range");
}

async function checkComposition(workspace: number, pid: number, dir: string) {
  postMessage(button(workspace, "페이지 구성"), BM_CLICK, 0, 0);
  const dlg = await until("page composer", () => dialogFor(pid, "PDF 페이지 구성"));
  const list = findChildWindow(dlg, "ListBox");
  const count = Number(sendMessage(list, 0x018b /* LB_GETCOUNT */, 0, 0));
  if (count < 4) throw new Error("Composition is missing its source PDFs");
  const select = (i: number) => {
    sendMessage(list, 0x0185 /* LB_SETSEL */, 0, -1);
    sendMessage(list, 0x0185, 1, i);
    sendMessage(dlg, WM_COMMAND, (1 << 16) | getWindowLong(list, GWL_ID), list);
  };
  select(0);
  await click(dlg, "90° 회전");
  await click(dlg, "복제");
  if (Number(sendMessage(list, 0x018b, 0, 0)) !== count + 1) throw new Error("Composition duplicate failed");
  await click(dlg, "뒤로");
  await click(dlg, "앞으로");
  await click(dlg, "제거");
  if (Number(sendMessage(list, 0x018b, 0, 0)) !== count) throw new Error("Composition removal failed");
  select(0);
  sendMessage(list, 0x0185, 1, count - 1);
  sendMessage(dlg, WM_COMMAND, (1 << 16) | getWindowLong(list, GWL_ID), list);
  postMessage(button(dlg, "선택 PDF 저장"), BM_CLICK, 0, 0);
  const dest = join(dir, "페이지 구성.pdf");
  await fillPathDialog(pid, "구성한 PDF 저장", dest, "save");
  await until("composed PDF saved", () => existsSync(dest) && !isWindowVisible(dlg));
  const inspect = (part: string) => Bun.spawnSync([EXE, "show", dest, part]).stdout.toString();
  if (inspect("pages").match(/page \d+ = /g)?.length !== 2 || inspect("pages/1/Rotate").trim() !== "90")
    throw new Error("Composition lost its selected pages or rotation");
  if (!inspect("pages/1/Contents").includes("Problem 1")) throw new Error("Composition lost source text");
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
    for (const name of ["열기", "검색", "목차", "인쇄", "더보기"]) {
      if (!button(workspace, name)) throw new Error(`Missing frequent action: ${name}`);
    }
    const readerWidth = getClientRect(canvas).right;
    await click(workspace, "쪽 미리보기");
    await until("thumbnail pane", () => getClientRect(canvas).right < readerWidth);
    await click(workspace, "쪽 미리보기");
    await until("thumbnail pane closed", () => getClientRect(canvas).right === readerWidth);
    await click(workspace, "원본 → 청칠판");
    await until("configured colors restored", () => {
      const p = captureWindowPixels(canvas)!;
      const i = (Math.floor(p.h * 0.55) * p.w + Math.floor(p.w / 2)) * 4;
      return p.data[i] < 100 && p.data[i + 1] < 100 && p.data[i + 2] < 100;
    });
    await click(workspace, "청칠판 → 원본");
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
    await checkWorkspace(frame, canvas, emptySheet);
    await checkSelectionTools(emptySheet, 0);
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
      await checkWorkspace(frame, canvas, emptySheet);
      captureWindowToPng(frame, join(dir, `dual-${width}.png`));
    }
    moveWindow(frame, 30, 30, 1280, 950);
    sendCommand(frame, cmdId("CmdToggleFullscreen"));
    await until("fullscreen hides workspace", () => !isWindowVisible(workspace) && isWindowVisible(canvas));
    sendCommand(frame, cmdId("CmdToggleFullscreen"));
    await until("fullscreen restores dual workspace", () => isWindowVisible(emptySheet));
    await checkWorkspace(frame, canvas, emptySheet);
    const modeHeight = () => {
      const r = getWindowRect(button(workspace, "문제지 만들기"));
      return r.bottom - r.top;
    };
    const normalHeight = modeHeight();
    for (const scale of [1.25, 1.5, 0.75, 1]) {
      sendCommand(frame, cmdId("CmdDebugToggleDpiOverride"));
      await until(`workspace DPI ${scale}`, () => Math.abs(modeHeight() - normalHeight * scale) <= 2);
      await checkWorkspace(frame, canvas, emptySheet);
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
      await checkSelectionTools(sheet, 1);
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
    const selected = selectionBounds(sheet);
    drag(sheet, 8, getClientRect(sheet).bottom - 70, 8, getClientRect(sheet).bottom - 70);
    await checkSelectionTools(sheet, 0);
    const x = Math.round((selected.left + selected.right) / 2);
    const y = Math.round((selected.top + selected.bottom) / 2);
    drag(sheet, x, y, x, y);
    await checkSelectionTools(sheet, 1);
    const reselected = selectionBounds(sheet);
    if (JSON.stringify(selected) !== JSON.stringify(reselected)) throw new Error("Selection shifted the paper");
    sendMessage(sheet, WM_LBUTTONDOWN, MK_LBUTTON | MK_CONTROL, packCoords(x, y));
    sendMessage(sheet, WM_LBUTTONUP, MK_CONTROL, packCoords(x, y));
    await checkSelectionTools(sheet, 0);
    drag(sheet, x, y, x, y);
    await checkSelectionTools(sheet, 1);

    sendCommand(frame, cmdId("CmdGoToNextPage"));
    await until("second PDF page", () => paperBounds(canvas, "blue"));
    sheet = await capture("blue", 2);
    await drop(sheet);
    await confirm(sheet);
    sendCommand(frame, cmdId("CmdProblemSheet"));
    await until("reopen sheet", () => isWindowVisible(sheet));
    await click(sheet, "모두 선택");
    await checkSelectionTools(sheet, 2);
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
    await checkSelectionTools(sheet, 0);

    const save = await until("save button", () => button(workspace, "PDF 내보내기"));
    postMessage(save, BM_CLICK, 0, 0);
    await selectSheetPages(proc.pid!);
    const dialog = await until("A4 output filename", () => dialogFor(proc.pid!, "A4 문제지 PDF 저장"));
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
      await projectFile(freshSheet, reopened.pid!, "save", copy, "다른 이름으로 저장");
      if (!(await savedProject(freshSheet, copy)).equals(project)) throw new Error("Restarted project differs");
      await checkSheetEditing(freshSheet, reopened.pid!, dir);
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
