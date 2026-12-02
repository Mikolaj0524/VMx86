#include "VgaWindow.h"

#include <dwmapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <utility>

#ifdef _MSC_VER
	#pragma comment(lib, "dwmapi.lib")
#endif

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
	#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

const wchar_t* const VgaWindow::BaseTitle = L"VMx86";
const wchar_t* const VgaWindow::ClassName = L"VMx86Window";

namespace {

	const int64
		StableMs = 0,
		MaxDelayMs = StableMs * 4
	;

	COLORREF GetColor(int index) {
		switch (index) {
			case 0: return RGB(0, 0, 0);
			case 1: return RGB(0, 0, 170);
			case 2: return RGB(0, 170, 0);
			case 3: return RGB(0, 170, 170);
			case 4: return RGB(170, 0, 0);
			case 5: return RGB(170, 0, 170);
			case 6: return RGB(170, 85, 0);
			case 7: return RGB(170, 170, 170);
			case 8: return RGB(85, 85, 85);
			case 9: return RGB(85, 85, 255);
			case 10: return RGB(85, 255, 85);
			case 11: return RGB(85, 255, 255);
			case 12: return RGB(255, 85, 85);
			case 13: return RGB(255, 85, 255);
			case 14: return RGB(255, 255, 85);
			default: return RGB(255, 255, 255);
		}
	}

	void SendScancodes(const std::function<void(uint8)>& handler, std::initializer_list<uint8> codes) {
		for (uint8 b : codes)
			handler(b);
	}
}

VgaWindow::VgaWindow(VgaDevice* vga, std::function<void(uint8)> keyboard, std::function<void(int, int, bool, bool, bool)> mouse) : device(vga), onKey(std::move(keyboard)), onMouse(std::move(mouse)) {

}

VgaWindow::~VgaWindow() {
	Stop();
}

void VgaWindow::RequestStop() {
	stopRequested = true;
	running = false;
	if (cancelVp)
		cancelVp();
}

void VgaWindow::CloseFromWorker() {
	stopRequested = true;
	running = false;

	HWND target = hwnd;
	if (target != nullptr && IsWindow(target) && !closePosted.exchange(true))
		PostMessageW(target, WM_CLOSE, 0, 0);

	if (cancelVp)
		cancelVp();
}

void VgaWindow::Stop() {
	stopRequested = true;
	running = false;

	if (cancelVp)
		cancelVp();

	if (renderThread.joinable())
		renderThread.join();

	if (vmThread.joinable())
		vmThread.join();
}

int VgaWindow::Run(WorkerFn vmWorker, CancelFn cancelVm) {
	cancelVp = std::move(cancelVm);
	stopRequested = false;
	closePosted = false;

	HINSTANCE instance = GetModuleHandleW(nullptr);

	appIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IC_LARGE), IMAGE_ICON, 128, 128, LR_SHARED | LR_DEFAULTCOLOR));

	WNDCLASSEXW wc = {};
	wc.cbSize = sizeof(WNDCLASSEXW);
	wc.style = CsHRedraw | CsVRedraw;
	wc.lpfnWndProc = WindowProc;
	wc.hInstance = instance;
	wc.hIcon = appIcon;
	wc.hIconSm = appIcon;
	wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
	wc.hbrBackground = nullptr;
	wc.lpszClassName = ClassName;

	if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
		throw std::runtime_error("[VW] Unable to register window class.");

	hwnd = CreateWindowExW(0, ClassName, BaseTitle, WsOverlappedWindow, 100, 100, 800, 600, nullptr, nullptr, instance, this);
	if (hwnd == nullptr)
		throw std::runtime_error("[VW] Unable to create VGA window.");

	BOOL useDark = TRUE;
	HRESULT hr = DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark));
	if (FAILED(hr)) {
		constexpr DWORD DwmaUseImmersiveDarkModeLegacy = 19;
		DwmSetWindowAttribute(hwnd, DwmaUseImmersiveDarkModeLegacy, &useDark, sizeof(useDark));
	}

	RAWINPUTDEVICE rid = {};
	rid.usUsagePage = 0x01;
	rid.usUsage = 0x02;
	rid.dwFlags = 0;
	rid.hwndTarget = hwnd;
	RegisterRawInputDevices(&rid, 1, sizeof(RAWINPUTDEVICE));

	ShowWindow(hwnd, SW_SHOW);
	UpdateWindow(hwnd);

	running = true;
	StartRendering(hwnd);

	if (vmWorker) {
		vmThread = std::thread([this, worker = std::move(vmWorker)]() mutable {
			worker(stopRequested, hwnd);
		});
	}

	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}

	Stop();
	hwnd = nullptr;
	lastSig.clear();
	return static_cast<int>(msg.wParam);
}

LRESULT CALLBACK VgaWindow::WindowProc(HWND targetHwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
	VgaWindow* self = nullptr;

	if (msg == WM_NCCREATE) {
		auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
		self = static_cast<VgaWindow*>(cs->lpCreateParams);
		SetWindowLongPtrW(targetHwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
		self->hwnd = targetHwnd;
	}
	else {
		self = reinterpret_cast<VgaWindow*>(GetWindowLongPtrW(targetHwnd, GWLP_USERDATA));
	}

	if (self != nullptr)
		return self->HandleMessage(targetHwnd, msg, wParam, lParam);

	return DefWindowProcW(targetHwnd, msg, wParam, lParam);
}

LRESULT VgaWindow::HandleMessage(HWND targetHwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
	switch (msg) {
		case WM_ERASEBKGND:
			return 1;

		case WM_LBUTTONDOWN:
			if (!mouseCaptured)
				CaptureMouse(targetHwnd);
			return 0;

		case WM_INPUT:
			HandleRawMouse(targetHwnd, lParam);
			return DefWindowProcW(targetHwnd, msg, wParam, lParam);

		case WM_KEYDOWN:
		case WM_KEYUP:
			HandleKey(static_cast<uint32>(wParam), static_cast<int64>(lParam), msg == WM_KEYUP);
			return 0;

		case WM_SYSKEYDOWN:
		case WM_SYSKEYUP:
			if (static_cast<uint32>(wParam) == VkF4)
				break;

			HandleKey(static_cast<uint32>(wParam), static_cast<int64>(lParam), msg == WM_SYSKEYUP);
			return 0;

		case WM_SYSCHAR:
			return 0;

		case WM_KILLFOCUS:
			ReleaseMouse();
			ReleaseKeys();
			break;

		case WM_PAINT: {
			PAINTSTRUCT ps;
			HDC hdc = BeginPaint(targetHwnd, &ps);

			try {
				if (device != nullptr && running.load())
					PaintFrame(hdc, targetHwnd);
			}
			catch (...) {}

			EndPaint(targetHwnd, &ps);
			return 0;
		}

		case WM_CLOSE:
			RequestStop();
			DestroyWindow(targetHwnd);
			return 0;

		case WM_DESTROY:
			RequestStop();
			ReleaseMouse();
			hwnd = nullptr;
			PostQuitMessage(0);
			return 0;
		}

	return DefWindowProcW(targetHwnd, msg, wParam, lParam);
}

void VgaWindow::StartRendering(HWND hwnd) {
	renderThread = std::thread([this, hwnd]() {
		bool lastBlink = false;
		while (running.load() && !stopRequested.load() && hwnd != nullptr) {
			bool state = ((GetTickCount64() / 500) % 2) == 0;
			bool changed = (device != nullptr && device->IsTextMode() && device->IsCursorVisible() && state != lastBlink);
			lastBlink = state;

			if (device != nullptr && (FrameChanged() || changed)) {
				if (running.load() && !stopRequested.load() && IsWindow(hwnd))
					InvalidateRect(hwnd, nullptr, FALSE);
			}

			std::this_thread::sleep_for(std::chrono::milliseconds(16));
		}
		});
}

bool VgaWindow::FrameChanged() {
	try {
		int64 now = static_cast<int64>(GetTickCount64());
		if (now - lastCheck < 16)
			return false;

		lastCheck = now;

		std::vector<uint8> cur = device->GetSignature();
		bool same = (cur.size() == lastSig.size() && std::memcmp(cur.data(), lastSig.data(), cur.size()) == 0);

		if (StableMs == 0) {
			if (same)
				return false;

			lastSig = std::move(cur);
			return true;
		}

		if (!same) {
			lastSig = std::move(cur);
			lastChange = now;
			if (!framePending) {
				framePending = true;
				pendingSince = now;
			}
		}

		if (framePending && (now - lastChange >= StableMs || now - pendingSince >= MaxDelayMs)) {
			framePending = false;
			return true;
		}

		return false;
	}
	catch (...) {
		return false;
	}
}

RECT VgaWindow::GetViewport(int clientW, int clientH, int srcW, int srcH) const {
	if (clientW <= 0 || clientH <= 0 || srcW <= 0 || srcH <= 0)
		return RECT{ 0, 0, (std::max)(0, clientW), (std::max)(0, clientH) };

	double targetA = static_cast<double>(srcW) / static_cast<double>(srcH);
	if (device != nullptr && device->IsTextMode())
		targetA = 4.0 / 3.0;

	double clientA = static_cast<double>(clientW) / static_cast<double>(clientH);

	int outW = clientW;
	int outH = clientH;

	if (clientA > targetA) {
		outH = clientH;
		outW = (std::max)(1, static_cast<int>(std::llround(static_cast<double>(outH) * targetA)));
	}
	else if (clientA < targetA) {
		outW = clientW;
		outH = (std::max)(1, static_cast<int>(std::llround(static_cast<double>(outW) / targetA)));
	}

	int offsetX = (clientW - outW) / 2;
	int offsetY = (clientH - outH) / 2;
	return RECT{ offsetX, offsetY, offsetX + outW, offsetY + outH };
}

void VgaWindow::RenderText(HDC hdc, const RECT& dstRect) {
	int dstW = (std::max)(1, static_cast<int>(dstRect.right - dstRect.left));
	int dstH = (std::max)(1, static_cast<int>(dstRect.bottom - dstRect.top));

	int cellW = (std::max)(1, dstW / VgaDevice::TextColumns);
	int cellH = (std::max)(1, dstH / VgaDevice::TextRows);

	HFONT font = CreateFontW(cellH, cellW, 0, 0, 400, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Consolas");
	HFONT oldFont = static_cast<HFONT>(SelectObject(hdc, font));
	SetBkMode(hdc, TRANSPARENT);


	bool blinkOn = ((GetTickCount64() / 500) % 2) == 0;
	bool drawCursor = device->IsCursorVisible() && blinkOn;
	int cursorCol = device->GetCursorColumn();
	int cursorRow = device->GetCursorRow();
	int cursorStart = device->GetCursorStartScanline();
	int cursorEnd = device->GetCursorEndScanline();


	for (int row = 0; row < VgaDevice::TextRows; ++row) {
		for (int col = 0; col < VgaDevice::TextColumns; ++col) {
			uint8 ch = device->GetTextCharacter(col, row);
			uint8 attribute = device->GetTextAttribute(col, row);

			COLORREF foreground = GetColor(attribute & 0x0F);
			COLORREF background = GetColor((attribute >> 4) & 0x07);

			int x = static_cast<int>(dstRect.left) + col * cellW;
			int y = static_cast<int>(dstRect.top) + row * cellH;
			RECT cell = { x, y, x + cellW, y + cellH };

			HBRUSH brush = CreateSolidBrush(background);
			FillRect(hdc, &cell, brush);
			DeleteObject(brush);

			SetTextColor(hdc, foreground);
			SetBkColor(hdc, background);

			wchar_t wc = (ch >= 32 && ch <= 126) ? static_cast<wchar_t>(ch) : L' ';
			TextOutW(hdc, x, y, &wc, 1);


			if (drawCursor && row == cursorRow && col == cursorCol) {
				int top = y + (cursorStart * cellH) / 16;
				int bottom = y + ((cursorEnd + 1) * cellH) / 16;
				if (bottom <= top)
					bottom = top + (std::max)(2, cellH / 8);

				RECT cursorRect = { x, top, x + cellW, (std::min)(y + cellH, bottom) };
				HBRUSH cursorBrush = CreateSolidBrush(foreground);
				FillRect(hdc, &cursorRect, cursorBrush);
				DeleteObject(cursorBrush);
			}
		}
	}

	SelectObject(hdc, oldFont);
	DeleteObject(font);
}

void VgaWindow::PaintFrame(HDC hdc, HWND targetHwnd) {
	RECT rect;
	if (!GetClientRect(targetHwnd, &rect))
		return;

	int w = rect.right;
	int h = rect.bottom;
	if (w <= 0 || h <= 0)
		return;

	HDC dc = CreateCompatibleDC(hdc);
	HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
	HBITMAP prevBmp = static_cast<HBITMAP>(SelectObject(dc, bmp));

	HBRUSH bgBrush = CreateSolidBrush(RGB(0, 0, 0));
	FillRect(dc, &rect, bgBrush);
	DeleteObject(bgBrush);

	int srcW = device->GetWidth();
	int srcH = device->GetHeight();
	RECT dst = GetViewport(w, h, srcW, srcH);
	int dstW = (std::max)(1, static_cast<int>(dst.right - dst.left));
	int dstH = (std::max)(1, static_cast<int>(dst.bottom - dst.top));

	if (device->IsTextMode()) {
		RenderText(dc, dst);
	}
	else {
		std::vector<uint8> pixels = device->GetFrameBufferBgra();

		BITMAPINFO info = {};
		info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
		info.bmiHeader.biWidth = srcW;
		info.bmiHeader.biHeight = -srcH;
		info.bmiHeader.biPlanes = 1;
		info.bmiHeader.biBitCount = 32;
		info.bmiHeader.biCompression = BiRgb;
		info.bmiHeader.biSizeImage = static_cast<DWORD>(srcW * srcH * 4);

		SetStretchBltMode(dc, ColorOnColor);
		StretchDIBits(dc, dst.left, dst.top, dstW, dstH, 0, 0, srcW, srcH, pixels.data(), &info, DibRgbColors, Srccopy);
	}

	BitBlt(hdc, 0, 0, w, h, dc, 0, 0, Srccopy);

	SelectObject(dc, prevBmp);
	DeleteObject(bmp);
	DeleteDC(dc);
}

void VgaWindow::HandleKey(uint32 vk, int64 lParam, bool release) {
	auto handler = onKey;
	if (!handler || stopRequested.load())
		return;

	bool rctrl = (vk == 0x11 && ((lParam >> 24) & 1) != 0);
	if (rctrl && mouseCaptured && !release) {
		ReleaseMouse();
		return;
	}

	if (rctrl && release && std::find(pressedKeys.begin(), pressedKeys.end(), 0x11D) == pressedKeys.end())
		return;

	if (vk == VkF11) {
		bool repeat = ((lParam >> 30) & 1) != 0;
		if (!release && !repeat)
			SendScancodes(handler, { 0x1D, 0x38, 0xE0, 0x53, 0xE0, 0xD3, 0xB8, 0x9D });

		return;
	}

	int scan = static_cast<int>((lParam >> 16) & 0x7F);
	bool ext = ((lParam >> 24) & 1) != 0;

	if (scan == 0)
		return;

	int key = scan | (ext ? 0x100 : 0);
	if (release)
		pressedKeys.erase(std::remove(pressedKeys.begin(), pressedKeys.end(), key), pressedKeys.end());
	else if (std::find(pressedKeys.begin(), pressedKeys.end(), key) == pressedKeys.end())
		pressedKeys.push_back(key);

	if (ext)
		handler(0xE0);

	handler(static_cast<uint8>(release ? (scan | 0x80) : scan));
}

void VgaWindow::ReleaseKeys() {
	auto handler = onKey;
	if (handler) {
		for (int key : pressedKeys) {
			if (key == 0x137)
				continue;

			if ((key & 0x100) != 0)
				handler(0xE0);

			handler(static_cast<uint8>((key & 0x7F) | 0x80));
		}
	}
	pressedKeys.clear();
}

void VgaWindow::CenterMouse(HWND targetHwnd) {
	RECT client;
	if (!GetClientRect(targetHwnd, &client))
		return;

	POINT center = { client.right / 2, client.bottom / 2 };
	ClientToScreen(targetHwnd, &center);
	SetCursorPos(center.x, center.y);
}

void VgaWindow::ReleaseMouse() {
	if (!mouseCaptured)
		return;

	mouseCaptured = false;
	ClipCursor(nullptr);
	ReleaseCapture();
	ShowCursor(TRUE);

	leftDown = false;
	rightDown = false;
	middleDown = false;

	if (onMouse)
		onMouse(0, 0, false, false, false);

	if (hwnd != nullptr && IsWindow(hwnd))
		SetWindowTextW(hwnd, BaseTitle);
}

void VgaWindow::CaptureMouse(HWND targetHwnd) {
	if (mouseCaptured || !onMouse || stopRequested.load())
		return;

	RECT client;
	if (!GetClientRect(targetHwnd, &client))
		return;

	mouseCaptured = true;
	SetCapture(targetHwnd);
	ShowCursor(FALSE);

	POINT topLeft = { 0, 0 };
	ClientToScreen(targetHwnd, &topLeft);
	RECT clip = { topLeft.x, topLeft.y, topLeft.x + client.right, topLeft.y + client.bottom };
	ClipCursor(&clip);

	CenterMouse(targetHwnd);
	std::wstring title = std::wstring(BaseTitle) + L" | press right [CTRL] to release mouse";
	SetWindowTextW(targetHwnd, title.c_str());
}

void VgaWindow::HandleRawMouse(HWND targetHwnd, LPARAM lParam) {
	if (!mouseCaptured || !onMouse || stopRequested.load())
		return;

	UINT size = 0;
	GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER));
	if (size == 0)
		return;

	std::vector<BYTE> buffer(size);
	if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, buffer.data(), &size, sizeof(RAWINPUTHEADER)) != size)
		return;

	const RAWINPUT* raw = reinterpret_cast<const RAWINPUT*>(buffer.data());
	if (raw->header.dwType != RIM_TYPEMOUSE)
		return;

	int dx = raw->data.mouse.lLastX;
	int dy = raw->data.mouse.lLastY;
	USHORT flags = raw->data.mouse.usButtonFlags;

	if ((flags & RI_MOUSE_LEFT_BUTTON_DOWN) != 0)
		leftDown = true;

	if ((flags & RI_MOUSE_LEFT_BUTTON_UP) != 0)
		leftDown = false;

	if ((flags & RI_MOUSE_RIGHT_BUTTON_DOWN) != 0)
		rightDown = true;

	if ((flags & RI_MOUSE_RIGHT_BUTTON_UP) != 0)
		rightDown = false;

	if ((flags & RI_MOUSE_MIDDLE_BUTTON_DOWN) != 0)
		middleDown = true;

	if ((flags & RI_MOUSE_MIDDLE_BUTTON_UP) != 0)
		middleDown = false;

	if (dx != 0 || dy != 0 || flags != 0) {
		onMouse(dx, dy, leftDown, rightDown, middleDown);
		CenterMouse(targetHwnd);
		if (IsWindow(targetHwnd))
			InvalidateRect(targetHwnd, nullptr, FALSE);
	}
}