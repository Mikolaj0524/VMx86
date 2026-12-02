#pragma once

#include "utils.h"
#include "VgaDevice.h"
#include "resource.h"

#include <atomic>
#include <functional>
#include <thread>
#include <vector>
#include <windows.h>

class VgaWindow {
	public:
		using WorkerFn = std::function<void(std::atomic<bool>& stopFlag, HWND targetHwnd)>;
		using CancelFn = std::function<void()>;

		VgaWindow(VgaDevice* vga, std::function<void(uint8)> keyboard = nullptr, std::function<void(int, int, bool, bool, bool)> mouse = nullptr);
		~VgaWindow();

		int Run(WorkerFn vmWorker, CancelFn cancelVm = nullptr);
		void RequestStop();
		void CloseFromWorker();

	private:
		static constexpr uint32
			WsOverlappedWindow = 0x00CF0000,
			CsHRedraw = 0x0002,
			CsVRedraw = 0x0001,
			VkF4 = 0x73,
			VkF11 = 0x7A,
			BiRgb = 0,
			DibRgbColors = 0,
			Srccopy = 0x00CC0020
		;

		static constexpr int ColorOnColor = 3;
		static const wchar_t* const BaseTitle;
		static const wchar_t* const ClassName;

		VgaDevice* device = nullptr;
		std::function<void(uint8)> onKey;
		std::function<void(int, int, bool, bool, bool)> onMouse;
		CancelFn cancelVp;

		HICON appIcon = nullptr;

		HWND hwnd = nullptr;
		std::thread vmThread;
		std::thread renderThread;

		std::atomic<bool> running{ false };
		std::atomic<bool> stopRequested{ false };
		std::atomic<bool> closePosted{ false };

		bool mouseCaptured = false;
		bool leftDown = false;
		bool rightDown = false;
		bool middleDown = false;
		bool framePending = false;

		int64 pendingSince = 0;
		int64 lastChange = 0;
		int64 lastCheck = 0;

		std::vector<int> pressedKeys;
		std::vector<uint8> lastSig;

		static LRESULT CALLBACK WindowProc(HWND targetHwnd, UINT msg, WPARAM wParam, LPARAM lParam);
		LRESULT HandleMessage(HWND targetHwnd, UINT msg, WPARAM wParam, LPARAM lParam);

		void StartRendering(HWND targetHwnd);
		void Stop();

		RECT GetViewport(int clientW, int clientH, int srcW, int srcH) const;
		bool FrameChanged();
		void RenderText(HDC hdc, const RECT& dstRect);
		void PaintFrame(HDC hdc, HWND targetHwnd);

		void HandleKey(uint32 vk, int64 lParam, bool release);
		void ReleaseKeys();
		void CenterMouse(HWND targetHwnd);
		void ReleaseMouse();
		void CaptureMouse(HWND targetHwnd);
		void HandleRawMouse(HWND targetHwnd, LPARAM lParam);
};