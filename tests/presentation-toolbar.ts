import assert from "node:assert/strict";
import { copyFileSync, existsSync, mkdirSync, readdirSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control";
import { assemblePdf, cmdId, EXE, pollUntil, runStandalone, tmpPath, writeAppdata } from "./util";
import { findCanvas, killAndWait, launchControlled, sendCommand } from "./win-automation";
import {
  captureWindowPixels,
  enumChildWindows,
  enumWindows,
  findVisibleChildWindow,
  getClassName,
  getClientRect,
  getControlText,
  getWindowLong,
  getWindowPid,
  getWindowText,
  isWindowEnabled,
  isWindowVisible,
  MK_LBUTTON,
  packCoords,
  postMessage,
  sendMessage,
  typeControlText,
  VK_ESCAPE,
  WM_KEYDOWN,
  WM_KEYUP,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_MOUSEMOVE,
} from "./winapi";

const BM_CLICK = 0x00f5;
const GWL_ID = -12;
const VK_F5 = 0x74;
const LB_GETCOUNT = 0x018b;
const LB_GETCURSEL = 0x0188;
const CB_SHOWDROPDOWN = 0x014f;
const CB_GETDROPPEDSTATE = 0x0157;
const greenBoard = 0x093b22;
const whiteBoard = 0xffffff;
const penColor = 0xe65036;
const bluePen = 0x2c72e6;

function pixelColor(hwnd: number, x: number, y: number) {
  const pixels = captureWindowPixels(hwnd);
  assert.ok(pixels);
  const i = 4 * (Math.floor(y) * pixels.w + Math.floor(x));
  return (pixels.data[i + 2]! << 16) | (pixels.data[i + 1]! << 8) | pixels.data[i]!;
}

function boardPicker(hwnd: number, label = "배경") {
  let picker = 0;
  enumChildWindows(hwnd, (child) => {
    if (getClassName(child) === "ComboBox" && getControlText(child, 40).startsWith(label)) picker = child;
    return !picker;
  });
  assert.ok(picker, label);
  return picker;
}

async function changePen(hwnd: number, label: string, key: number, value: string) {
  const picker = boardPicker(hwnd, label);
  press(picker, key);
  await pollUntil(
    () => getControlText(picker, 40),
    (text) => text === `${label} · ${value}`,
  );
}

async function changeCaptureDefault(frame: number, pid: number, previous: number, next: number) {
  sendCommand(frame, cmdId("CmdOptions"));
  let picker = 0;
  const dialog = await pollUntil(
    () => {
      let found = 0;
      enumWindows((hwnd) => {
        if (getWindowPid(hwnd) !== pid || getWindowText(hwnd) !== "Settings" || !isWindowVisible(hwnd)) return true;
        enumChildWindows(hwnd, (child) => {
          if (getClassName(child) === "ComboBox" && sendMessage(child, 0x0146 /* CB_GETCOUNT */, 0, 0) === 3n) {
            picker = child;
            found = hwnd;
          }
          return !found;
        });
        return !found;
      });
      return found;
    },
    Boolean,
    { error: "capture default setting missing" },
  );
  assert.equal(Number(sendMessage(picker, 0x0147 /* CB_GETCURSEL */, 0, 0)), previous);
  sendMessage(picker, 0x014e /* CB_SETCURSEL */, next, 0);
  const r = getClientRect(dialog);
  clickPoint(dialog, r.right - r.right / 16, r.bottom - r.right / 32);
  await pollUntil(
    () => isWindowVisible(dialog),
    (visible) => !visible,
    { error: "Settings OK did not close the dialog" },
  );
}

function clickPoint(hwnd: number, x: number, y: number) {
  const point = packCoords(Math.floor(x), Math.floor(y));
  sendMessage(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, point);
  sendMessage(hwnd, WM_LBUTTONUP, 0, point);
}

function press(frame: number, key: number) {
  postMessage(frame, WM_KEYDOWN, key, 1);
  postMessage(frame, WM_KEYUP, key, 0xc0000001);
}

function visibleControl(parent: number, label: string) {
  let found = 0;
  enumChildWindows(parent, (hwnd) => {
    if (isWindowVisible(hwnd) && getWindowText(hwnd) === label) found = hwnd;
    return !found;
  });
  return found;
}

function clickTool(parent: number, label: string) {
  const button = visibleControl(parent, label);
  assert.ok(button, label);
  sendMessage(button, BM_CLICK, 0, 0);
}

function lowerPageColor(canvas: number) {
  const pixels = captureWindowPixels(canvas);
  assert.ok(pixels);
  const i = 4 * (Math.floor(pixels.h * 0.7) * pixels.w + Math.floor(pixels.w / 2));
  return pixels.data[i + 2]! - pixels.data[i]!;
}

function findDialog(pid: number, title: string) {
  let found = 0;
  enumWindows((hwnd) => {
    if (getWindowPid(hwnd) === pid && getWindowText(hwnd) === title && isWindowVisible(hwnd)) found = hwnd;
    return !found;
  });
  return found;
}

function findBoard(pid: number) {
  return findDialog(pid, "발표 칠판");
}

async function openCapturePicker(workspace: number, pid: number) {
  const save = visibleControl(workspace, "PDF 저장");
  assert.ok(save && isWindowEnabled(save));
  postMessage(save, BM_CLICK, 0, 0);
  return pollUntil(() => findDialog(pid, "저장할 캡처 선택"), Boolean);
}

async function chooseCaptureOutput(
  workspace: number,
  pid: number,
  output: "combined" | "separate",
  selection?: string | number[],
) {
  const picker = await openCapturePicker(workspace, pid);
  const next = visibleControl(picker, "다음");
  assert.equal(sendMessage(visibleControl(picker, "하나의 PDF로 저장"), 0xf0 /* BM_GETCHECK */, 0, 0), 1n);
  if (output === "separate") clickTool(picker, "각각 PDF로 저장");
  if (typeof selection === "string") {
    clickTool(picker, "페이지 범위");
    assert.equal(isWindowEnabled(next), false);
    const edit = findVisibleChildWindow(picker, "Edit");
    typeControlText(edit, "1,99");
    assert.equal(isWindowEnabled(next), false, "invalid ranges cannot export a partial PDF");
    typeControlText(edit, selection);
  } else if (selection) {
    clickTool(picker, "직접 선택");
    const items = findVisibleChildWindow(picker, "SysListView32");
    assert.equal(isWindowEnabled(next), false);
    for (const page of selection) {
      press(items, 0x24 /* Home */);
      for (let i = 1; i < page; i++) press(items, 0x28 /* Down */);
      press(items, 0x20 /* Space */);
      await pollUntil(
        () => sendMessage(items, 0x102c /* LVM_GETITEMSTATE */, page - 1, 0xf000),
        (s) => s === 0x2000n,
        { error: `capture ${page} was not checked` },
      );
    }
  }
  assert.ok(isWindowEnabled(next));
  postMessage(next, BM_CLICK, 0, 0);
}

async function saveCapturePdf(workspace: number, pid: number, path: string, selection?: string | number[]) {
  await chooseCaptureOutput(workspace, pid, "combined", selection);
  const dialog = await pollUntil(() => findDialog(pid, "캡처 목록 PDF 저장"), Boolean);
  const edit = await pollUntil(() => {
    let found = 0;
    enumChildWindows(dialog, (child) => {
      if (getClassName(child) === "Edit" && getControlText(child) === "EduTool_캡처.pdf") found = child;
      return !found;
    });
    return found;
  }, Boolean);
  typeControlText(edit, path);
  press(edit, 0x0d /* VK_RETURN */);
  await pollUntil(() => existsSync(path), Boolean, { error: "capture list PDF was not saved" });
}

async function captureArchive(workspace: number, pid: number, path: string, save: boolean) {
  postMessage(visibleControl(workspace, save ? "목록 저장" : "목록 불러오기"), BM_CLICK, 0, 0);
  const dlg = await pollUntil(() => findDialog(pid, save ? "캡처 목록 저장" : "캡처 목록 불러오기"), Boolean);
  const edit = await pollUntil(() => {
    let h = 0;
    enumChildWindows(dlg, (c) => {
      if (getClassName(c) === "Edit" && getWindowLong(c, GWL_ID) === (save ? 1001 : 1148) && isWindowVisible(c)) h = c;
      return !h;
    });
    return h;
  }, Boolean);
  typeControlText(edit, path);
  press(edit, 0x0d);
  await pollUntil(
    () => isWindowVisible(dlg),
    (v) => !v,
  );
}

async function selectCaptureFolder(pid: number, folder: string) {
  const dialog = await pollUntil(() => findDialog(pid, "캡처 PDF 저장 폴더"), Boolean);
  const edit = await pollUntil(
    () => {
      let found = 0;
      enumChildWindows(dialog, (child) => {
        if (
          getClassName(child) === "Edit" &&
          getWindowLong(child, GWL_ID) === 0x0480 /* edt1 */ &&
          isWindowVisible(child)
        )
          found = child;
        return !found;
      });
      return found;
    },
    Boolean,
    { error: "folder name field missing" },
  );
  typeControlText(edit, folder);
  assert.equal(getControlText(edit), folder);
  const accept = visibleControl(dialog, "이 폴더에 저장");
  assert.ok(accept);
  postMessage(accept, BM_CLICK, 0, 0);
  await pollUntil(
    () => isWindowVisible(dialog),
    (visible) => !visible,
    { error: "folder not accepted" },
  );
}

function verifyCapturePdf(
  path: string,
  pages: NonNullable<ReturnType<typeof captureWindowPixels>>[],
  dpiScale: number,
  probes: { page: number; x: number; y: number; color: number }[] = [],
) {
  const run = (...args: string[]) => {
    const p = Bun.spawnSync([EXE, ...args], { timeout: 15000 });
    assert.equal(p.exitCode, 0, p.stderr.toString());
    return p.stdout.toString();
  };
  assert.equal(run("show", path, "pages").match(/page \d+ = /g)?.length, pages.length);
  run("draw", "-r", "96", "-F", "ppm", "-o", tmpPath("capture-page-%d.ppm"), path);
  const margin = Math.round(14 * dpiScale);
  for (const [i, board] of pages.entries()) {
    const ppm = readFileSync(tmpPath(`capture-page-${i + 1}.ppm`));
    const header = /^P6\n(\d+) (\d+)\n255\n/.exec(ppm.toString("ascii", 0, 64));
    assert.ok(header);
    const w = Number(header[1]),
      h = Number(header[2]);
    for (const probe of probes.filter((p) => p.page === i + 1)) {
      const dst = header[0].length + ((probe.y - margin) * w + probe.x - margin) * 3;
      for (let c = 0; c < 3; c++) {
        assert.ok(
          Math.abs(ppm[dst + c]! - ((probe.color >> ((2 - c) * 8)) & 255)) < 6,
          `PDF pixel at ${probe.x},${probe.y}`,
        );
      }
    }
    assert.ok(
      Math.abs(w - board.w + 2 * margin) <= 1 && Math.abs(h - board.h + margin + Math.round(42 * dpiScale)) <= 1,
    );
    let samples = 0,
      differences = 0,
      inkSamples = 0,
      exportedInk = 0;
    const rgbAt = (at: number) => (board.data[at + 2]! << 16) | (board.data[at + 1]! << 8) | board.data[at]!;
    const neighbors = [0, -4, 4, -4 * board.w, 4 * board.w];
    for (let y = 0; y < h; y += 2) {
      for (let x = 0; x < w; x += 2) {
        const src = ((y + margin) * board.w + x + margin) * 4;
        const dst = header[0].length + (y * w + x) * 3;
        samples++;
        const different = [0, 1, 2].some(
          (channel) => Math.abs(board.data[src + 2 - channel]! - ppm[dst + channel]!) > 5,
        );
        if (different) {
          // At an ink edge the two renderers can blend different amounts of the adjacent colors.
          const colors = neighbors.map((offset) => rgbAt(src + offset));
          const inkEdge = colors.includes(penColor) || colors.includes(bluePen);
          if (
            !inkEdge ||
            [0, 1, 2].some((c) => {
              const channel = colors.map((rgb) => (rgb >> (8 * (2 - c))) & 255);
              return ppm[dst + c]! < Math.min(...channel) - 5 || ppm[dst + c]! > Math.max(...channel) + 5;
            })
          )
            differences++;
        }
        const color = rgbAt(src);
        if ((color === penColor || color === bluePen) && neighbors.every((offset) => rgbAt(src + offset) === color)) {
          inkSamples++;
          if ([0, 1, 2].every((c) => Math.abs(ppm[dst + c]! - ((color >> (8 * (2 - c))) & 255)) < 25)) exportedInk++;
        }
      }
    }
    // Editing handles and interpolated image edges can differ by a few pixels.
    assert.ok(differences / samples < 0.005, `page ${i + 1} differs from its board (${differences}/${samples})`);
    if (inkSamples) assert.ok(exportedInk >= inkSamples * 0.95, `PDF ink pixels: ${exportedInk}/${inkSamples}`);
  }
}

function boardProblem(hwnd: number) {
  const pixels = captureWindowPixels(hwnd);
  assert.ok(pixels);
  const { w, h, data } = pixels;
  let left = w,
    top = h,
    right = 0,
    bottom = 0;
  for (let y = 0; y < h; y += 3) {
    for (let x = 0; x < w; x += 3) {
      const i = 4 * (y * w + x);
      if (data[i + 2]! < 180 || data[i + 1]! > 60 || data[i]! > 60) continue;
      left = Math.min(left, x);
      top = Math.min(top, y);
      right = Math.max(right, x);
      bottom = Math.max(bottom, y);
    }
  }
  return { left, top, right, bottom, width: right - left, height: bottom - top };
}

function dragOnBoard(hwnd: number, x: number, y: number, dx: number, dy: number) {
  const end = packCoords(x + dx, y + dy);
  sendMessage(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, packCoords(x, y));
  sendMessage(hwnd, WM_MOUSEMOVE, MK_LBUTTON, end);
  sendMessage(hwnd, WM_LBUTTONUP, 0, end);
}

export async function testit(): Promise<void> {
  const pdf = tmpPath("presentation-toolbar.pdf");
  const page = "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 800] /Resources << >> /Contents 5 0 R >>";
  const bands = "1 0 0 rg 0 400 600 400 re f\n0 0 1 rg 0 0 600 400 re f";
  writeFileSync(
    pdf,
    assemblePdf([
      "<< /Type /Catalog /Pages 2 0 R >>",
      "<< /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] >>",
      page,
      page,
      `<< /Length ${bands.length} >>\nstream\n${bands}\nendstream`,
    ]),
    "latin1",
  );
  const dir = writeAppdata(
    "presentation-toolbar-settings",
    "DefaultDisplayMode = single page\nOriginalDocumentColors = true\nUiLanguage = en",
  );
  const other = tmpPath("presentation-other.pdf");
  copyFileSync(pdf, other);
  const { frame, proc, client } = await launchControlled(["-appdata", dir, other, pdf], { saveSettings: true });
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    const workspace = findVisibleChildWindow(frame, "EduToolPaperWorkspace");
    clickTool(workspace, "전체 화면 발표");
    const mode = async () => String((await client.request(ControlCommand.TestDisplayMode, ["get"]))[1]);
    const before = await pollUntil(mode, (s) => s.includes("presentation=1"), {
      error: "reader button did not start presentation",
    });
    const canvas = findCanvas(frame);
    const rect = getClientRect(canvas);
    const at = (x: number, y: number) => packCoords(Math.floor(rect.right * x), Math.floor(rect.bottom * y));
    const move = (x: number, y: number) => sendMessage(canvas, WM_MOUSEMOVE, 0, at(x, y));
    const toolbar = () => visibleControl(canvas, "발표 도구");
    move(0.5, 0.5);
    assert.equal(toolbar(), 0);
    move(0.5, 0.98);
    const bar = toolbar();
    assert.ok(bar, "bottom edge reveals the toolbar");
    clickTool(bar, "원본 → 청칠판");
    await pollUntil(() => visibleControl(bar, "청칠판 → 원본"), Boolean);
    clickTool(bar, "청칠판 → 원본");
    await pollUntil(() => visibleControl(bar, "원본 → 청칠판"), Boolean);
    move(0.5, 0.5);
    assert.equal(toolbar(), 0, "body hides the toolbar");
    move(0.5, 0.98);
    clickTool(bar, "다음");
    await pollUntil(
      () => client.chapterInfo(),
      (s) => s.page === 2,
    );
    await pollUntil(
      () => lowerPageColor(canvas),
      (value) => value < -128,
      { error: "blue lower half before zoom" },
    );
    move(0.5, 0.98);
    clickTool(bar, "영역 확대");
    assert.equal(toolbar(), 0);
    sendMessage(canvas, WM_LBUTTONDOWN, MK_LBUTTON, at(0.5, 0.48));
    sendMessage(canvas, WM_MOUSEMOVE, MK_LBUTTON, at(0.45, 0.32));
    sendMessage(canvas, WM_LBUTTONUP, 0, at(0.45, 0.32));
    const zoomed = await mode();
    assert.ok(zoomed.includes("presentation=1") && zoomed !== before, "drag zooms within the presentation");
    await pollUntil(
      () => lowerPageColor(canvas),
      (value) => value > 128,
      { error: "selected red region did not fill the view" },
    );
    move(0.5, 0.98);
    clickTool(bar, "캡처 후 이동");
    sendMessage(canvas, WM_LBUTTONDOWN, MK_LBUTTON, at(0.56, 0.52));
    sendMessage(canvas, WM_MOUSEMOVE, MK_LBUTTON, at(0.36, 0.4));
    postMessage(canvas, WM_LBUTTONUP, 0, at(0.36, 0.4));
    const board = await pollUntil(() => findBoard(proc.pid!), Boolean, { error: "capture board did not open" });
    assert.equal(pixelColor(board, 3, 3), whiteBoard, "follow uses white for original PDF colors");
    const stage = getClientRect(board);
    assert.ok(stage.right >= rect.right && stage.bottom >= rect.bottom, "board covers the presentation");
    const first = await pollUntil(
      () => boardProblem(board),
      (r) => r.width > 30 && r.height > 30,
      { error: "captured PDF pixels missing from the board" },
    );
    const cropAspect = (0.2 * rect.right) / (0.12 * rect.bottom);
    assert.ok(Math.abs(first.width / first.height / cropAspect - 1) < 0.04, "only the dragged region was captured");
    const dx = -Math.round(first.width / 10),
      dy = Math.round(first.height / 10);
    dragOnBoard(board, Math.floor((first.left + first.right) / 2), Math.floor((first.top + first.bottom) / 2), dx, dy);
    const moved = await pollUntil(
      () => boardProblem(board),
      (r) => Math.abs(r.left - first.left - dx) <= 3 && Math.abs(r.top - first.top - dy) <= 3,
      { error: "dragging the problem did not move it" },
    );
    dragOnBoard(board, moved.right, moved.bottom, -Math.round(moved.width / 4), -Math.round(moved.height / 4));
    const small = await pollUntil(
      () => boardProblem(board),
      (r) => Math.abs(r.width / moved.width - 0.75) < 0.03,
      { error: "corner drag did not resize the capture" },
    );
    assert.ok(
      Math.abs(small.height / moved.height - 0.75) < 0.03 &&
        Math.abs(small.left - moved.left) <= 3 &&
        Math.abs(small.top - moved.top) <= 3,
      "resize keeps aspect and opposite corner",
    );
    dragOnBoard(board, small.left, small.top, -Math.round(small.width / 12), -Math.round(small.height / 12));
    const larger = await pollUntil(
      () => boardProblem(board),
      (r) => r.width > small.width * 1.05,
      { error: "top-left handle did not enlarge the capture" },
    );
    assert.ok(
      Math.abs(larger.right - small.right) <= 3 &&
        Math.abs(larger.bottom - small.bottom) <= 3 &&
        Math.abs(larger.width / larger.height / cropAspect - 1) < 0.04,
      "opposite corner stays anchored while enlarging",
    );
    const inkX = Math.round(larger.left + larger.width * 0.25);
    const inkY = Math.round(larger.top + larger.height * 0.4);
    const strokeLength = Math.round(larger.width * 0.5);
    const middle = inkX + Math.round(strokeLength / 2);
    const underInk = pixelColor(board, middle, inkY);
    clickTool(board, "펜");
    dragOnBoard(board, inkX, inkY, strokeLength, 0);
    assert.equal(pixelColor(board, middle, inkY), penColor);
    const blueY = inkY + 20;
    const edge = Math.floor(Math.min(stage.right - 28, stage.bottom - 56) * 0.0038);
    const blueProbeX = inkX + Math.round(strokeLength * 0.75);
    dragOnBoard(board, blueProbeX, blueY, 0, 0);
    await changePen(board, "색상", 0x28, "파랑");
    await changePen(board, "굵기", 0x28, "굵게");
    dragOnBoard(board, inkX, blueY, strokeLength, 0);
    assert.equal(pixelColor(board, blueProbeX, blueY), bluePen, "new line covers the earlier red dot");
    assert.equal(pixelColor(board, blueProbeX, blueY + edge), bluePen, "new width extends to the edge probe");
    assert.equal(pixelColor(board, blueProbeX, inkY + edge), underInk, "older red line kept its width");
    clickTool(board, "지우개");
    dragOnBoard(board, middle, inkY - 30, 0, 60);
    assert.equal(pixelColor(board, middle, inkY), underInk, "partial erasure reveals the problem");
    assert.equal(pixelColor(board, inkX + 2, inkY), penColor);
    clickTool(board, "이동");
    const whitePage = captureWindowPixels(board);
    assert.ok(whitePage);
    press(board, VK_ESCAPE);
    await pollUntil(
      () => findBoard(proc.pid!),
      (hwnd) => !hwnd,
      { error: "Esc did not close the board" },
    );
    assert.equal(await mode(), zoomed, "Esc returns to the zoomed presentation");
    assert.equal((await client.chapterInfo()).page, 2);
    assert.ok(lowerPageColor(canvas) > 128, "original problem position restored");
    press(frame, VK_ESCAPE);
    await pollUntil(mode, (s) => s === before, { error: (s) => `Esc: expected ${before}, zoomed ${zoomed}, got ${s}` });
    assert.equal((await client.chapterInfo()).page, 2);
    await pollUntil(
      () => lowerPageColor(canvas),
      (value) => value < -128,
      { error: "Esc did not restore page position" },
    );
    move(0.5, 0.98);
    clickTool(bar, "영역 확대");
    sendMessage(canvas, WM_LBUTTONDOWN, MK_LBUTTON, at(0.5, 0.5));
    press(frame, VK_ESCAPE);
    await pollUntil(
      () => {
        move(0.5, 0.98);
        return toolbar();
      },
      Boolean,
      { error: "Esc did not cancel the drag" },
    );
    sendMessage(canvas, WM_LBUTTONUP, 0, at(0.5, 0.5));
    assert.equal(await mode(), before);
    press(frame, VK_ESCAPE);
    await pollUntil(mode, (s) => s.includes("presentation=0"));
    sendCommand(frame, cmdId("CmdOriginalDocumentColors"));
    press(frame, VK_F5);
    await pollUntil(mode, (s) => s.includes("presentation=1"), { error: "F5 did not start presentation" });
    move(0.5, 0.98);
    clickTool(toolbar(), "캡처 후 이동");
    sendMessage(canvas, WM_LBUTTONDOWN, MK_LBUTTON, at(0.45, 0.63));
    sendMessage(canvas, WM_MOUSEMOVE, MK_LBUTTON, at(0.53, 0.74));
    postMessage(canvas, WM_LBUTTONUP, 0, at(0.53, 0.74));
    const blueBoard = await pollUntil(() => findBoard(proc.pid!), Boolean);
    assert.equal(pixelColor(blueBoard, 3, 3), greenBoard, "follow uses green for chalkboard view");
    const greenPage = captureWindowPixels(blueBoard);
    assert.ok(greenPage);
    press(blueBoard, VK_ESCAPE);
    await pollUntil(
      () => findBoard(proc.pid!),
      (hwnd) => !hwnd,
    );
    move(0.5, 0.98);
    clickTool(toolbar(), "캡처 후 이동");
    sendMessage(canvas, WM_LBUTTONDOWN, MK_LBUTTON, at(0.45, 0.44));
    sendMessage(canvas, WM_MOUSEMOVE, MK_LBUTTON, at(0.52, 0.56));
    postMessage(canvas, WM_LBUTTONUP, 0, at(0.52, 0.56));
    const mixedBoard = await pollUntil(() => findBoard(proc.pid!), Boolean);
    const mixedPage = captureWindowPixels(mixedBoard);
    assert.ok(mixedPage);
    press(mixedBoard, VK_ESCAPE);
    await pollUntil(
      () => findBoard(proc.pid!),
      (hwnd) => !hwnd,
    );
    move(0.5, 0.98);
    clickTool(toolbar(), "발표 종료");
    await pollUntil(mode, (s) => s.includes("presentation=0"));

    const tabs = await pollUntil(() => findVisibleChildWindow(workspace, "SysTabControl32"), Boolean);
    const TCM_SETCURFOCUS = 0x1330;
    assert.equal(sendMessage(tabs, 0x1304 /* TCM_GETITEMCOUNT */, 0, 0), 2n);
    sendMessage(tabs, TCM_SETCURFOCUS, 1, 0);
    const rows = await pollUntil(() => findVisibleChildWindow(workspace, "ListBox"), Boolean, {
      error: () =>
        `capture rows missing, selected tab=${sendMessage(tabs, 0x130b, 0, 0)}, canvas=${isWindowVisible(canvas)}`,
    });
    assert.equal(isWindowVisible(canvas), false);
    assert.equal(sendMessage(rows, LB_GETCOUNT, 0, 0), 3n);
    const selected = () => Number(sendMessage(rows, LB_GETCURSEL, 0, 0));
    assert.equal(selected(), 2, "new capture selected");
    const rowHeight = Number(sendMessage(rows, 0x01a1 /* LB_GETITEMHEIGHT */, 0, 0));
    clickPoint(rows, 20, rowHeight * 1.5);
    clickTool(workspace, "위로");
    assert.equal(selected(), 0);
    assert.equal(isWindowEnabled(visibleControl(workspace, "위로")), false);
    const cancelled = await openCapturePicker(workspace, proc.pid!);
    clickTool(cancelled, "취소");
    assert.equal(findDialog(proc.pid!, "캡처 목록 PDF 저장"), 0);
    const output = join(dir, "캡처 목록.pdf");
    await saveCapturePdf(workspace, proc.pid!, output);
    verifyCapturePdf(output, [greenPage, whitePage, mixedPage], rowHeight / 70, [
      { page: 2, x: inkX + 2, y: inkY, color: penColor },
      { page: 2, x: middle, y: inkY, color: underInk },
      { page: 2, x: blueProbeX, y: blueY, color: bluePen },
      { page: 2, x: blueProbeX, y: blueY + edge, color: bluePen },
      { page: 2, x: blueProbeX, y: inkY + edge, color: underInk },
    ]);
    const rangePdf = join(dir, "범위.pdf");
    await saveCapturePdf(workspace, proc.pid!, rangePdf, "3, 2-3, 2");
    verifyCapturePdf(rangePdf, [whitePage, mixedPage], rowHeight / 70);
    const directPdf = join(dir, "직접 선택.pdf");
    await saveCapturePdf(workspace, proc.pid!, directPdf, [3, 1]);
    verifyCapturePdf(directPdf, [greenPage, mixedPage], rowHeight / 70);
    const folder = join(dir, "개별 캡처");
    mkdirSync(folder);
    await chooseCaptureOutput(workspace, proc.pid!, "separate", [2, 1]);
    await selectCaptureFolder(proc.pid!, folder);
    const firstFile = join(folder, "캡처_001.pdf");
    const secondFile = join(folder, "캡처_002.pdf");
    await pollUntil(() => existsSync(secondFile), Boolean);
    assert.deepEqual(readdirSync(folder).sort(), ["캡처_001.pdf", "캡처_002.pdf"]);
    verifyCapturePdf(firstFile, [greenPage], rowHeight / 70);
    verifyCapturePdf(secondFile, [whitePage], rowHeight / 70);
    const firstBytes = readFileSync(firstFile),
      secondBytes = readFileSync(secondFile);
    await chooseCaptureOutput(workspace, proc.pid!, "separate", "3");
    await selectCaptureFolder(proc.pid!, folder);
    const thirdFile = join(folder, "캡처_003.pdf");
    await pollUntil(() => existsSync(thirdFile), Boolean);
    verifyCapturePdf(thirdFile, [mixedPage], rowHeight / 70);
    assert.deepEqual(readFileSync(firstFile), firstBytes);
    assert.deepEqual(readFileSync(secondFile), secondBytes);
    clickPoint(rows, 20, rowHeight * 2.5);
    clickTool(workspace, "삭제");
    const previewColor = (index: number) => pixelColor(rows, rowHeight * 0.15, (index + 0.16) * rowHeight);
    assert.equal(previewColor(0), greenBoard);
    assert.equal(previewColor(1), whiteBoard, "white background follows the capture during reordering");
    clickPoint(rows, 20, rowHeight * 1.5);
    const reopen = async () => {
      postMessage(visibleControl(workspace, "칠판에서 열기"), BM_CLICK, 0, 0);
      return pollUntil(() => findBoard(proc.pid!), Boolean);
    };
    const reopened = await reopen();
    assert.equal(pixelColor(reopened, blueProbeX, blueY + edge), bluePen, "split stroke kept its color and width");
    assert.equal(getControlText(boardPicker(reopened, "색상"), 40), "색상 · 파랑");
    assert.equal(getControlText(boardPicker(reopened, "굵기"), 40), "굵기 · 굵게");
    assert.equal(pixelColor(reopened, inkX + 2, inkY), penColor, "capture ink survived Esc and reordering");
    assert.equal(pixelColor(reopened, middle, inkY), underInk);
    assert.equal(pixelColor(reopened, 3, 3), whiteBoard, "Esc preserved the capture background");
    assert.equal(sendMessage(boardPicker(reopened), 0x0147 /* CB_GETCURSEL */, 0, 0), 1n);
    const picker = boardPicker(reopened);
    sendMessage(picker, CB_SHOWDROPDOWN, 1, 0);
    press(picker, 0x26 /* VK_UP */);
    press(picker, VK_ESCAPE);
    await pollUntil(
      () => sendMessage(picker, CB_GETDROPPEDSTATE, 0, 0),
      (open) => open === 0n,
    );
    assert.equal(findBoard(proc.pid!), reopened, "Esc dismisses the open chooser");
    assert.equal(pixelColor(reopened, 3, 3), whiteBoard, "cancelled choice preserves the saved background");
    sendMessage(picker, CB_SHOWDROPDOWN, 1, 0);
    press(picker, 0x26 /* VK_UP */);
    press(picker, 0x0d /* VK_RETURN */);
    await pollUntil(
      () => pixelColor(reopened, 3, 3),
      (c) => c === greenBoard,
      { error: "green board did not repaint" },
    );
    assert.deepEqual(boardProblem(reopened), larger, "reordered capture kept its original image and exact placement");
    dragOnBoard(
      reopened,
      Math.floor((larger.left + larger.right) / 2),
      Math.floor((larger.top + larger.bottom) / 2),
      24,
      -12,
    );
    const edited = boardProblem(reopened);
    assert.notEqual(edited.left, larger.left);
    const closeBoard = async (hwnd: number) => {
      press(hwnd, VK_ESCAPE);
      await pollUntil(
        () => findBoard(proc.pid!),
        (board) => !board,
      );
      assert.ok(isWindowVisible(rows), "Esc returns to capture list");
    };
    await closeBoard(reopened);
    assert.equal(previewColor(1), greenBoard, "list preview reflects the latest edit");
    clickPoint(rows, 20, rowHeight / 2);
    clickTool(workspace, "아래로");
    assert.equal(selected(), 1);
    assert.equal(isWindowEnabled(visibleControl(workspace, "아래로")), false);
    clickTool(workspace, "삭제");
    assert.equal(sendMessage(rows, LB_GETCOUNT, 0, 0), 1n);
    assert.equal(selected(), 0);
    await changeCaptureDefault(frame, proc.pid!, 0, 2);
    const remaining = await reopen();
    assert.equal(pixelColor(remaining, 3, 3), greenBoard, "changing the default preserves the existing capture");
    assert.deepEqual(
      boardProblem(remaining),
      edited,
      "second board edit survived reorder and deletion of the other capture",
    );
    const editedPage = captureWindowPixels(remaining);
    assert.ok(editedPage);
    await closeBoard(remaining);
    clickTool(workspace, "빈 페이지");
    assert.equal(selected(), 1, "new blank is selected at the end of the list");
    assert.equal(previewColor(1), whiteBoard, "blank uses the configured whiteboard default");
    clickTool(workspace, "위로");
    assert.equal(selected(), 0);
    const mixedBlankPdf = join(dir, "빈 페이지 포함.pdf");
    await saveCapturePdf(workspace, proc.pid!, mixedBlankPdf);
    const blank = await reopen();
    dragOnBoard(blank, 1, 1, 65, 40);
    const whiteBlank = captureWindowPixels(blank);
    assert.ok(whiteBlank);
    assert.equal(pixelColor(blank, 1, 1), whiteBoard, "empty board has no corner handles");
    verifyCapturePdf(mixedBlankPdf, [whiteBlank, editedPage], rowHeight / 70);
    const blankY = Math.floor(stage.bottom / 2);
    assert.equal(pixelColor(blank, inkX + 2, inkY), whiteBoard, "new blank has its own ink");
    dragOnBoard(blank, 60, blankY, stage.right - 120, 0);
    assert.equal(pixelColor(blank, 65, blankY), penColor, "blank opens with the pen selected");
    dragOnBoard(blank, 100, blankY + 30, 0, 0);
    assert.equal(pixelColor(blank, 100, blankY + 30), penColor, "a pen tap leaves a dot");
    await changePen(blank, "색상", 0x28, "파랑");
    await changePen(blank, "굵기", 0x28, "굵게");
    dragOnBoard(blank, 60, blankY - 60, stage.right - 120, 0);
    dragOnBoard(blank, 100, blankY + 60, 0, 0);
    await changePen(blank, "굵기", 0x24 /* VK_HOME */, "가늘게");
    const thinY = blankY - 160;
    dragOnBoard(blank, 60, thinY, stage.right - 120, 0);
    assert.equal(pixelColor(blank, 180, thinY + edge), whiteBoard, "thin stroke leaves the edge clear");
    clickTool(blank, "지우개");
    const eraseX = Math.floor(stage.right / 2);
    sendMessage(blank, WM_LBUTTONDOWN, MK_LBUTTON, packCoords(eraseX, blankY - 30));
    sendMessage(blank, WM_MOUSEMOVE, 0, packCoords(60, blankY - 30));
    sendMessage(blank, WM_MOUSEMOVE, MK_LBUTTON, packCoords(eraseX, blankY + 30));
    sendMessage(blank, WM_LBUTTONUP, 0, packCoords(eraseX, blankY + 30));
    assert.equal(pixelColor(blank, Math.floor(stage.right / 2), blankY), whiteBoard);
    press(boardPicker(blank), 0x26 /* VK_UP */);
    await pollUntil(
      () => pixelColor(blank, 3, 3),
      (c) => c === greenBoard,
    );
    await closeBoard(blank);
    assert.equal(previewColor(0), greenBoard);
    const preview = captureWindowPixels(rows);
    assert.ok(preview);
    let inkPixels = 0,
      bluePixels = 0;
    for (let y = Math.floor(rowHeight * 0.25); y < rowHeight * 0.8; y++) {
      for (let x = Math.ceil(rowHeight * 0.22); x < rowHeight; x++) {
        const p = (y * preview.w + x) * 4;
        if (preview.data[p + 2]! > preview.data[p]! && preview.data[p + 2]! > 30) inkPixels++;
        if (preview.data[p]! > preview.data[p + 2]! && preview.data[p]! > (greenBoard & 255) + 10) bluePixels++;
      }
    }
    assert.ok(inkPixels > 5, "the blank page thumbnail shows its ink");
    assert.ok(bluePixels > 5, "the same thumbnail contains blue ink");
    const dpi = rowHeight / 70;
    const gap = Math.round(6 * dpi),
      margin = Math.round(14 * dpi);
    const thumbScale = Math.min(
      Math.round(110 * dpi) / (stage.right - 2 * margin),
      (rowHeight - 2 * gap) / (stage.bottom - margin - Math.round(42 * dpi)),
    );
    const blueCoverage = (boardY: number) => {
      const center = gap + Math.round((boardY - margin) * thumbScale);
      let sum = 0;
      for (let y = center - 2; y <= center + 2; y++) {
        for (let x = Math.round(rowHeight * 0.3); x < rowHeight * 0.8; x++) {
          sum += Math.max(0, preview.data[4 * (y * preview.w + x)]! - (greenBoard & 255));
        }
      }
      return sum;
    };
    const thinCoverage = blueCoverage(thinY);
    const thickCoverage = blueCoverage(blankY - 60);
    assert.ok(
      thinCoverage > 0 && thickCoverage > thinCoverage * 2,
      `thumbnail preserves relative pen widths (thin ${thinCoverage}, thick ${thickCoverage})`,
    );
    const reopenedBlank = await reopen();
    assert.equal(pixelColor(reopenedBlank, 3, 3), greenBoard);
    assert.equal(pixelColor(reopenedBlank, 65, blankY), penColor);
    assert.equal(pixelColor(reopenedBlank, 180, blankY - 60 + edge), bluePen);
    assert.equal(pixelColor(reopenedBlank, 180, thinY), bluePen);
    assert.equal(pixelColor(reopenedBlank, 180, thinY + edge), greenBoard);
    assert.equal(
      pixelColor(reopenedBlank, Math.floor(stage.right / 2), blankY),
      greenBoard,
      "erasure survives background changes",
    );
    const greenBlank = captureWindowPixels(reopenedBlank);
    assert.ok(greenBlank);
    await closeBoard(reopenedBlank);
    await chooseCaptureOutput(workspace, proc.pid!, "separate", [1]);
    await selectCaptureFolder(proc.pid!, folder);
    const blankFile = join(folder, "캡처_004.pdf");
    await pollUntil(() => existsSync(blankFile), Boolean);
    verifyCapturePdf(blankFile, [greenBlank], rowHeight / 70, [
      { page: 1, x: 100, y: blankY + 30, color: penColor },
      { page: 1, x: 100, y: blankY + 60, color: bluePen },
      { page: 1, x: 180, y: blankY - 60 + edge, color: bluePen },
      { page: 1, x: 180, y: thinY, color: bluePen },
      { page: 1, x: 180, y: thinY + edge, color: greenBoard },
      { page: 1, x: Math.floor(stage.right / 2), y: blankY, color: greenBoard },
    ]);
    const resources = Bun.spawnSync([EXE, "show", blankFile, "pages/1/Resources/XObject"]);
    assert.equal(resources.exitCode, 0);
    assert.equal(resources.stdout.toString().trim(), "null", "blank PDF ink is vector content");
    const archive = join(dir, "수업.educap");
    await captureArchive(workspace, proc.pid!, archive, true);
    await pollUntil(() => existsSync(archive), Boolean);
    const back = await reopen();
    assert.ok(visibleControl(back, "캡처 1/2"));
    clickTool(back, "실행 취소");
    assert.equal(pixelColor(back, Math.floor(stage.right / 2), blankY), penColor, "undo restores an erased segment");
    clickTool(back, "다시 실행");
    assert.equal(pixelColor(back, Math.floor(stage.right / 2), blankY), greenBoard);
    clickTool(back, "다음");
    const other = await pollUntil(
      () => findBoard(proc.pid!),
      (h) => !!h && h !== back,
    );
    assert.ok(visibleControl(other, "캡처 2/2"));
    clickTool(other, "배치 초기화");
    assert.ok(visibleControl(other, "100%"));
    clickTool(other, "+");
    assert.ok(visibleControl(other, "110%"));
    assert.equal(pixelColor(other, inkX + 2, inkY), penColor, "reset and zoom leave ink in place");
    clickTool(other, "이전");
    const firstAgain = await pollUntil(
      () => findBoard(proc.pid!),
      (h) => !!h && h !== other,
    );
    await closeBoard(firstAgain);
    assert.equal(selected(), 0);
    clickTool(workspace, "격자 보기");
    const grid = await pollUntil(
      () => findVisibleChildWindow(workspace, "ListBox"),
      (h) => !!h && h !== rows,
    );
    assert.equal(sendMessage(grid, LB_GETCOUNT, 0, 0), 2n);
    const gridBounds = getClientRect(grid);
    const columns = Math.floor(gridBounds.right / ((210 * rowHeight) / 70));
    if (columns >= 2) {
      clickPoint(grid, gridBounds.right / columns + 10, 30);
      assert.equal(sendMessage(grid, LB_GETCURSEL, 0, 0), 1n, "two captures occupy adjacent grid columns");
    }
    clickPoint(grid, 20, 30);
    clickTool(workspace, "목록 보기");
    clickTool(workspace, "삭제");
    clickTool(workspace, "삭제");
    await captureArchive(workspace, proc.pid!, archive, false);
    await pollUntil(
      () => sendMessage(rows, LB_GETCOUNT, 0, 0),
      (n) => n === 2n,
    );
    const broken = join(dir, "손상.educap");
    writeFileSync(broken, readFileSync(archive).subarray(0, -1));
    await captureArchive(workspace, proc.pid!, broken, false);
    const warning = await pollUntil(() => findDialog(proc.pid!, "EduTool"), Boolean);
    const accept = await pollUntil(() => findVisibleChildWindow(warning, "Button"), Boolean, {
      error: "archive warning has no OK button",
    });
    postMessage(accept, BM_CLICK, 0, 0);
    await pollUntil(
      () => isWindowVisible(warning),
      (v) => !v,
    );
    assert.equal(sendMessage(rows, LB_GETCOUNT, 0, 0), 2n, "bad archive preserves current captures");
    const fromArchive = join(dir, "복원.pdf");
    await saveCapturePdf(workspace, proc.pid!, fromArchive);
    verifyCapturePdf(fromArchive, [greenBlank, editedPage], rowHeight / 70);
    clickTool(workspace, "삭제");
    assert.equal(sendMessage(rows, LB_GETCOUNT, 0, 0), 1n);
    sendCommand(frame, cmdId("CmdPrevTab"));
    await pollUntil(() => isWindowVisible(canvas), Boolean, { error: "second document should open in document view" });
    sendMessage(tabs, TCM_SETCURFOCUS, 1, 0);
    assert.equal(
      isWindowEnabled(visibleControl(workspace, "칠판에서 열기")),
      false,
      "other document has an empty list",
    );
    sendCommand(frame, cmdId("CmdNextTab"));
    await pollUntil(() => isWindowVisible(rows), Boolean, {
      error: "original document should restore its capture list",
    });
    assert.equal(sendMessage(rows, LB_GETCOUNT, 0, 0), 1n);
    const checkForcedBackground = async (expected: number) => {
      press(rows, VK_F5);
      await pollUntil(mode, (s) => s.includes("presentation=1"));
      assert.ok(isWindowVisible(canvas), "presentation from the list shows the PDF");
      move(0.5, 0.98);
      clickTool(toolbar(), "캡처 후 이동");
      sendMessage(canvas, WM_LBUTTONDOWN, MK_LBUTTON, at(0.45, 0.63));
      sendMessage(canvas, WM_MOUSEMOVE, MK_LBUTTON, at(0.53, 0.74));
      postMessage(canvas, WM_LBUTTONUP, 0, at(0.53, 0.74));
      const fresh = await pollUntil(() => findBoard(proc.pid!), Boolean);
      assert.equal(pixelColor(fresh, 3, 3), expected);
      press(fresh, VK_ESCAPE);
      await pollUntil(
        () => findBoard(proc.pid!),
        (h) => !h,
      );
      press(frame, VK_ESCAPE);
      await pollUntil(() => isWindowVisible(rows), Boolean);
      assert.equal(previewColor(1), expected);
      assert.equal(previewColor(0), greenBoard);
      clickTool(workspace, "삭제");
    };
    await checkForcedBackground(whiteBoard);
    await changeCaptureDefault(frame, proc.pid!, 2, 1);
    sendCommand(frame, cmdId("CmdOriginalDocumentColors"));
    await checkForcedBackground(greenBoard);
    await pollUntil(
      () => readFileSync(join(dir, "SumatraPDF-settings.txt"), "utf8"),
      (s) => /^CaptureDefaultBackground = green\s*$/m.test(s),
      { error: "new capture default did not persist to settings" },
    );
    clickTool(workspace, "삭제");
    assert.equal(sendMessage(rows, LB_GETCOUNT, 0, 0), 0n);
    assert.equal(isWindowEnabled(visibleControl(workspace, "PDF 저장")), false);
    assert.equal(isWindowEnabled(visibleControl(workspace, "칠판에서 열기")), false);
    clickTool(workspace, "빈 페이지");
    assert.equal(selected(), 0, "a blank can be the first item");
    assert.equal(previewColor(0), greenBoard, "blank honors always-green in original document colors");
    const onlyBlank = join(dir, "빈 칠판만.pdf");
    await saveCapturePdf(workspace, proc.pid!, onlyBlank, "1");
    const clean = await reopen();
    assert.equal(pixelColor(clean, 65, blankY), greenBoard, "a new page does not inherit writing");
    const cleanPage = captureWindowPixels(clean);
    assert.ok(cleanPage);
    verifyCapturePdf(onlyBlank, [cleanPage], rowHeight / 70);
    await closeBoard(clean);
    clickTool(workspace, "삭제");
    assert.equal(sendMessage(rows, LB_GETCOUNT, 0, 0), 0n);
    sendMessage(tabs, TCM_SETCURFOCUS, 0, 0);
    assert.ok(isWindowVisible(canvas), "document tab restores PDF");
    const readerMode = await mode();
    const readerPage = (await client.chapterInfo()).page;
    const readerRect = getClientRect(canvas);
    const readerPoint = (f: number) => packCoords(Math.floor(readerRect.right * f), Math.floor(readerRect.bottom * f));
    const dragReader = (tool: string) => {
      clickTool(workspace, tool);
      sendMessage(canvas, WM_LBUTTONDOWN, MK_LBUTTON, readerPoint(0.44));
      sendMessage(canvas, WM_MOUSEMOVE, MK_LBUTTON, readerPoint(0.56));
      postMessage(canvas, WM_LBUTTONUP, 0, readerPoint(0.56));
    };
    dragReader("영역 확대");
    await pollUntil(mode, (value) => value !== readerMode);
    press(frame, VK_ESCAPE);
    await pollUntil(mode, (value) => value === readerMode);
    dragReader("캡처 후 이동");
    const readerBoard = await pollUntil(() => findBoard(proc.pid!), Boolean);
    press(readerBoard, VK_ESCAPE);
    await pollUntil(
      () => findBoard(proc.pid!),
      (board) => !board,
    );
    assert.ok(isWindowVisible(canvas));
    assert.equal(await mode(), readerMode);
    assert.equal((await client.chapterInfo()).page, readerPage);
    sendMessage(tabs, TCM_SETCURFOCUS, 1, 0);
    assert.equal(sendMessage(rows, LB_GETCOUNT, 0, 0), 1n);
  } finally {
    client.close();
    await killAndWait(proc);
  }

  const restarted = await launchControlled(["-appdata", dir, pdf]);
  try {
    await changeCaptureDefault(restarted.frame, restarted.proc.pid!, 1, 1);
  } finally {
    restarted.client.close();
    await killAndWait(restarted.proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
