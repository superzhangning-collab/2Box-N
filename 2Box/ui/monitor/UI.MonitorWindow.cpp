module;
#include "sys_defs.h"
#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif
module UI.MonitorWindow;

import std;
import MainApp;
import Scheduler;
import Biz.Core;
import UI.Core;

namespace ui
{
	namespace
	{
		constexpr std::size_t COLUMN_COUNT = 5;
		constexpr std::size_t ROW_COUNT = 2;
		constexpr std::size_t CELL_COUNT = COLUMN_COUNT * ROW_COUNT;

		// 每个监控格子固定为 4:3；5 列 x 2 行时客户区为 1624x492（不含窗口边框）
		constexpr float CELL_WIDTH = 320.f;
		constexpr float CELL_HEIGHT = 240.f;
		constexpr float CELL_GAP = 4.f;
		constexpr int MONITOR_CLIENT_WIDTH = static_cast<int>(COLUMN_COUNT * CELL_WIDTH + (COLUMN_COUNT + 1) * CELL_GAP);
		constexpr int MONITOR_CLIENT_HEIGHT = static_cast<int>(ROW_COUNT * CELL_HEIGHT + (ROW_COUNT + 1) * CELL_GAP);

		constexpr UINT CAPTURE_MAX_WIDTH = 640;
		constexpr UINT CAPTURE_MAX_HEIGHT = 480;

		// 抓图目标帧率（约 25fps）。PrintWindow 本身有开销，过高反而拖慢整体。
		constexpr auto CAPTURE_INTERVAL = std::chrono::milliseconds(40);
		// 环境/线程映射同步频率，与画面帧率解耦，无需每次重绘都查询环境。
		constexpr auto ENV_SYNC_INTERVAL = std::chrono::milliseconds(500);

		std::unique_ptr<MonitorWindow> g_monitorWindow;

		// 每条抓图线程独占一套 GDI 资源，避免每帧反复创建/销毁 DC 和位图。
		// 只在目标尺寸变化时重建位图，稳态下每帧仅有 PrintWindow/StretchBlt/GetDIBits。
		class CaptureContext final
		{
		public:
			CaptureContext() : m_screenDc{GetDC(nullptr)}
			{
			}

			~CaptureContext()
			{
				if (m_dstDc)
				{
					if (m_dstOld)
					{
						SelectObject(m_dstDc, m_dstOld);
					}
					if (m_dstBitmap)
					{
						DeleteObject(m_dstBitmap);
					}
					DeleteDC(m_dstDc);
				}
				if (m_srcDc)
				{
					if (m_srcOld)
					{
						SelectObject(m_srcDc, m_srcOld);
					}
					if (m_srcBitmap)
					{
						DeleteObject(m_srcBitmap);
					}
					DeleteDC(m_srcDc);
				}
				if (m_screenDc)
				{
					ReleaseDC(nullptr, m_screenDc);
				}
			}

			CaptureContext(const CaptureContext&) = delete;
			CaptureContext& operator=(const CaptureContext&) = delete;

			bool capture(HWND hwnd, UINT& outWidth, UINT& outHeight, std::vector<std::byte>& pixels)
			{
				outWidth = 0;
				outHeight = 0;

				if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd) || !m_screenDc)
				{
					return false;
				}
				RECT windowRect{};
				if (!GetWindowRect(hwnd, &windowRect))
				{
					return false;
				}
				const LONG width = windowRect.right - windowRect.left;
				const LONG height = windowRect.bottom - windowRect.top;
				if (width <= 0 || height <= 0)
				{
					return false;
				}

				// 先把目标窗口完整画到内存 DC；多数窗口可用 PrintWindow 抓到被遮挡的内容
				if (!ensureSource(width, height))
				{
					return false;
				}
				if (!PrintWindow(hwnd, m_srcDc, PW_RENDERFULLCONTENT))
				{
					BitBlt(m_srcDc, 0, 0, width, height, m_screenDc, windowRect.left, windowRect.top, SRCCOPY);
				}

				// 监控墙单元格不需要原始分辨率，缩放后保存可显著降低内存占用
				const float scale = std::min({1.f,
				                              static_cast<float>(CAPTURE_MAX_WIDTH) / static_cast<float>(width),
				                              static_cast<float>(CAPTURE_MAX_HEIGHT) / static_cast<float>(height)});
				outWidth = std::max(1U, static_cast<UINT>(static_cast<float>(width) * scale));
				outHeight = std::max(1U, static_cast<UINT>(static_cast<float>(height) * scale));
				if (!ensureTarget(outWidth, outHeight))
				{
					return false;
				}
				StretchBlt(m_dstDc, 0, 0, outWidth, outHeight, m_srcDc, 0, 0, width, height, SRCCOPY);

				BITMAPINFO bitmapInfo{};
				bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
				bitmapInfo.bmiHeader.biWidth = static_cast<LONG>(outWidth);
				// 负高度让 GetDIBits 输出自上而下的行序，正好匹配 D2D 位图
				bitmapInfo.bmiHeader.biHeight = -static_cast<LONG>(outHeight);
				bitmapInfo.bmiHeader.biPlanes = 1;
				bitmapInfo.bmiHeader.biBitCount = 32;
				bitmapInfo.bmiHeader.biCompression = BI_RGB;

				pixels.resize(static_cast<std::size_t>(outWidth) * outHeight * 4);
				const int copiedLines = GetDIBits(m_dstDc, m_dstBitmap, 0, outHeight,
				                                 pixels.data(), &bitmapInfo, DIB_RGB_COLORS);
				if (copiedLines != static_cast<int>(outHeight))
				{
					pixels.clear();
					outWidth = 0;
					outHeight = 0;
					return false;
				}
				return true;
			}

		private:
			bool ensureSource(LONG width, LONG height)
			{
				if (m_srcDc && m_srcWidth == width && m_srcHeight == height)
				{
					return true;
				}
				if (!m_srcDc)
				{
					m_srcDc = CreateCompatibleDC(m_screenDc);
					if (!m_srcDc)
					{
						return false;
					}
				}
				if (m_srcBitmap)
				{
					SelectObject(m_srcDc, m_srcOld);
					DeleteObject(m_srcBitmap);
					m_srcBitmap = nullptr;
				}
				m_srcBitmap = CreateCompatibleBitmap(m_screenDc, width, height);
				if (!m_srcBitmap)
				{
					return false;
				}
				m_srcOld = SelectObject(m_srcDc, m_srcBitmap);
				m_srcWidth = width;
				m_srcHeight = height;
				return true;
			}

			bool ensureTarget(UINT width, UINT height)
			{
				if (m_dstDc && m_dstWidth == width && m_dstHeight == height)
				{
					return true;
				}
				if (!m_dstDc)
				{
					m_dstDc = CreateCompatibleDC(m_screenDc);
					if (!m_dstDc)
					{
						return false;
					}
				}
				if (m_dstBitmap)
				{
					SelectObject(m_dstDc, m_dstOld);
					DeleteObject(m_dstBitmap);
					m_dstBitmap = nullptr;
				}
				m_dstBitmap = CreateCompatibleBitmap(m_screenDc, width, height);
				if (!m_dstBitmap)
				{
					return false;
				}
				m_dstOld = SelectObject(m_dstDc, m_dstBitmap);
				m_dstWidth = width;
				m_dstHeight = height;
				return true;
			}

		private:
			HDC m_screenDc{};
			HDC m_srcDc{};
			HBITMAP m_srcBitmap{};
			HGDIOBJ m_srcOld{};
			LONG m_srcWidth{0};
			LONG m_srcHeight{0};
			HDC m_dstDc{};
			HBITMAP m_dstBitmap{};
			HGDIOBJ m_dstOld{};
			UINT m_dstWidth{0};
			UINT m_dstHeight{0};
		};
	}

	// 每个有内容的格子对应一条独立抓图线程。
	// 线程只使用 GDI，不触碰 D2D 资源；抓到的最新帧由 UI 线程取走绘制。
	class MonitorWorker final
	{
	public:
		explicit MonitorWorker(HWND target)
			: m_target{target}, m_thread([this](std::stop_token token) { run(token); })
		{
		}

		~MonitorWorker()
		{
			stop();
		}

		MonitorWorker(const MonitorWorker&) = delete;
		MonitorWorker& operator=(const MonitorWorker&) = delete;

		void stop()
		{
			m_thread.request_stop();
			if (m_thread.joinable())
			{
				m_thread.join();
			}
		}

		void setTarget(HWND hwnd) { m_target.store(hwnd); }
		HWND target() const { return m_target.load(); }

		void setPaused(bool paused) { m_paused.store(paused); }
		bool paused() const { return m_paused.load(); }

		// 取走最新帧；返回是否真的更换了画面（无新帧时 UI 无需重绘）
		bool takeFrame(UINT& width, UINT& height, std::vector<std::byte>& pixels)
		{
			std::lock_guard lock{m_mutex};
			if (m_paused.load() || !m_dirty || m_pixels.empty())
			{
				return false;
			}
			width = m_width;
			height = m_height;
			pixels.swap(m_pixels);
			m_width = 0;
			m_height = 0;
			m_dirty = false;
			return true;
		}

		// 是否有新帧等待 UI 绘制（供 UI 线程做脏检查，避免无谓重绘）
		bool hasNewFrame() const { return !m_paused.load() && m_dirty.load(); }

	private:
		void run(std::stop_token token)
		{
			// 复用同一套 GDI 资源；CaptureContext 的 DC/位图都只在本线程内使用
			CaptureContext capture;

			while (!token.stop_requested())
			{
				// 暂停时跳过抓图，只做可中断睡眠，保留最后一帧画面
				if (!m_paused.load())
				{
					const HWND hwnd = m_target.load();
					UINT width = 0;
					UINT height = 0;
					std::vector<std::byte> pixels;
					const bool ok = hwnd && capture.capture(hwnd, width, height, pixels);

					// 偶发抓图失败时保留上一帧，避免闪烁；目标真正失效由环境同步负责回收线程
					if (ok)
					{
						std::lock_guard lock{m_mutex};
						m_width = width;
						m_height = height;
						m_pixels = std::move(pixels);
						m_dirty = true;
					}
				}

				// 分段睡眠到下一次抓图，收到停止请求后最多再等 5ms
				constexpr int STEP_MS = 5;
				const int steps = static_cast<int>(CAPTURE_INTERVAL.count()) / STEP_MS;
				for (int i = 0; i < steps && !token.stop_requested(); ++i)
				{
					std::this_thread::sleep_for(std::chrono::milliseconds(STEP_MS));
				}
			}
		}

	private:
		std::atomic<HWND> m_target{nullptr};
		std::atomic<bool> m_paused{false};
		std::atomic<bool> m_dirty{false};
		std::jthread m_thread;
		std::mutex m_mutex;
		UINT m_width{0};
		UINT m_height{0};
		std::vector<std::byte> m_pixels;
	};

	// 覆盖整个客户区的透明控件，只负责把左键点击映射到某个格子。
	// 自身不绘制任何内容，画面仍由 MonitorWindow::draw 统一绘制。
	class MonitorClickLayer final : public ControlBase
	{
	public:
		explicit MonitorClickLayer(MonitorWindow* owner) noexcept
			: ControlBase(owner), m_monitor{owner}
		{
		}

	protected:
		void onClick(const MouseEvent& e) override
		{
			if (e.button == MouseEvent::ButtonType::Left && m_monitor)
			{
				// 命中测试在 MonitorWindow 内完成（需要访问渲染目标尺寸）
				m_monitor->handleClickAt(e.point);
			}
		}

	private:
		MonitorWindow* m_monitor;
	};

	// 固定尺寸：去掉可调整边框和最大化按钮（与 MainWindow 保持一致）
	static constexpr DWORD FIXED_WINDOW_STYLE = WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX;

	MonitorWindow::MonitorWindow()
		: WindowBase(WindowCreateParam{
		      .title = L"监控窗口",
		      .dwStyle = FIXED_WINDOW_STYLE,
		      .nWidth = MONITOR_CLIENT_WIDTH,
		      .nHeight = MONITOR_CLIENT_HEIGHT})
	{
		// 按 5x2 的 4:3 格子计算窗口尺寸，并限制在当前显示器工作区内
		const HWND hwnd = nativeHandle();
		HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
		MONITORINFO monitorInfo{sizeof(MONITORINFO)};
		if (GetMonitorInfoW(monitor, &monitorInfo))
		{
			const float dpiScale = dpiInfo().deviceToPhysical;

			// GetClientRect 与 GetWindowRect 的差值即标题栏和边框厚度
			RECT windowRect{};
			RECT clientRect{};
			GetWindowRect(hwnd, &windowRect);
			GetClientRect(hwnd, &clientRect);
			const int frameX = (windowRect.right - windowRect.left) - (clientRect.right - clientRect.left);
			const int frameY = (windowRect.bottom - windowRect.top) - (clientRect.bottom - clientRect.top);

			int width = static_cast<int>(static_cast<float>(MONITOR_CLIENT_WIDTH) * dpiScale + 0.5f) + frameX;
			int height = static_cast<int>(static_cast<float>(MONITOR_CLIENT_HEIGHT) * dpiScale + 0.5f) + frameY;

			const int workWidth = monitorInfo.rcWork.right - monitorInfo.rcWork.left;
			const int workHeight = monitorInfo.rcWork.bottom - monitorInfo.rcWork.top;
			constexpr int MARGIN = 40;
			const int maxWidth = std::max(1, workWidth - MARGIN);
			const int maxHeight = std::max(1, workHeight - MARGIN);
			if (width > maxWidth || height > maxHeight)
			{
				const float fit = std::min({1.f,
				                            static_cast<float>(maxWidth) / static_cast<float>(width),
				                            static_cast<float>(maxHeight) / static_cast<float>(height)});
				width = std::max(1, static_cast<int>(static_cast<float>(width) * fit + 0.5f));
				height = std::max(1, static_cast<int>(static_cast<float>(height) * fit + 0.5f));
			}

			const int left = monitorInfo.rcWork.left + std::max(0, (workWidth - width) / 2);
			const int top = monitorInfo.rcWork.top + std::max(0, (workHeight - height) / 2);
			setPhysicalRect(D2D1::RectF(static_cast<float>(left), static_cast<float>(top),
			                            static_cast<float>(left + width), static_cast<float>(top + height)));
		}
		// 尺寸确定后锁定，禁止拖拽边框与系统贴靠改变窗口大小
		lockCurrentSizeAsFixed();

		// 透明点击层覆盖整个客户区，接收格子暂停/恢复点击
		m_clickLayer = std::make_unique<MonitorClickLayer>(this);
		{
			RECT rc{};
			GetClientRect(hwnd, &rc);
			const float physicalToDevice = dpiInfo().physicalToDevice;
			m_clickLayer->setBounds(D2D1::RectF(0.f, 0.f,
			                                    static_cast<float>(rc.right - rc.left) * physicalToDevice,
			                                    static_cast<float>(rc.bottom - rc.top) * physicalToDevice));
		}

		syncEnvironments();

		// 环境/线程映射低频同步；画面重绘由新帧驱动，两者解耦
		app().get_scheduler().addPeriodicTimer(ENV_SYNC_INTERVAL,
		                                       [this] { syncEnvironments(); },
		                                       m_stopSource.get_token());
		// 以略高于抓图的频率检查新帧，及时触发重绘（约 25fps）
		app().get_scheduler().addPeriodicTimer(std::chrono::milliseconds(30),
		                                       [this] { checkNewFrames(); },
		                                       m_stopSource.get_token());
	}

	MonitorWindow::~MonitorWindow()
	{
		m_stopSource.request_stop();
		stopAllWorkers();
	}

	void MonitorWindow::onResize(float width, float height)
	{
		// 窗口大小变化时让透明点击层始终覆盖整个客户区
		if (m_clickLayer)
		{
			m_clickLayer->setBounds(D2D1::RectF(0.f, 0.f, width, height));
		}
	}

	HResult MonitorWindow::onCreateDeviceResources(ID2D1HwndRenderTarget* /*renderTarget*/)
	{
		// 设备资源重建后由 draw() 从各线程提供的最新帧重新创建位图
		// “已暂停”文字使用居中格式，只创建一次（IDWriteTextFormat 没有 Clone，直接用工厂创建）
		if (!m_pausedFormat)
		{
			if (IDWriteFactory* factory = app().dWriteFactory())
			{
				if (SUCCEEDED(factory->CreateTextFormat(
				        L"Segoe UI", nullptr,
				        DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
				        DWRITE_FONT_STRETCH_NORMAL, 16.f, L"", &m_pausedFormat)) &&
				    m_pausedFormat)
				{
					m_pausedFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
					m_pausedFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
					m_pausedFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
				}
			}
		}
		return S_OK;
	}

	void MonitorWindow::onDiscardDeviceResources()
	{
		for (MonitorCell& cell : m_cells)
		{
			cell.bitmap.reset();
		}
	}

	void MonitorWindow::onBeforeWindowDestroy()
	{
		m_stopSource.request_stop();
		// 窗口关闭时立即停止并回收所有格子的抓图线程
		stopAllWorkers();
		// 延迟释放，避免在当前窗口过程的调用栈中析构自己
		app().get_scheduler().addTask([] { g_monitorWindow.reset(); });
	}

	void MonitorWindow::stopAllWorkers()
	{
		for (auto& worker : m_workers)
		{
			if (worker)
			{
				worker->stop();
			}
		}
	}

	void MonitorWindow::updateBitmap(ID2D1HwndRenderTarget* renderTarget, MonitorCell& cell,
	                                 UINT width, UINT height, const std::vector<std::byte>& pixels)
	{
		if (pixels.empty() || width == 0 || height == 0)
		{
			cell.bitmap.reset();
			return;
		}

		const D2D1_SIZE_U size{D2D1::SizeU(width, height)};
		const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
			D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
		const UINT32 pitch = width * 4;

		if (!cell.bitmap)
		{
			if (FAILED(renderTarget->CreateBitmap(size, pixels.data(), pitch, props, &cell.bitmap)))
			{
				cell.bitmap.reset();
			}
			return;
		}

		const D2D1_SIZE_U oldSize = cell.bitmap->GetPixelSize();
		if (oldSize.width == size.width && oldSize.height == size.height)
		{
			cell.bitmap->CopyFromMemory(nullptr, pixels.data(), pitch);
		}
		else
		{
			cell.bitmap.reset();
			if (FAILED(renderTarget->CreateBitmap(size, pixels.data(), pitch, props, &cell.bitmap)))
			{
				cell.bitmap.reset();
			}
		}
	}

	void MonitorWindow::syncEnvironments()
	{
		std::vector<std::shared_ptr<biz::Env>> envs = biz::env_mgr().getAllEnv();
		std::sort(envs.begin(), envs.end(), [](const auto& lhs, const auto& rhs)
		{
			return lhs->getIndex() < rhs->getIndex();
		});

		bool changed = false;
		for (std::size_t i = 0; i < CELL_COUNT; ++i)
		{
			MonitorCell& cell = m_cells[i];
			if (i >= envs.size())
			{
				if (!cell.label.empty() || m_workers[i])
				{
					changed = true;
				}
				cell.label.clear();
				m_workers[i].reset();
				cell.bitmap.reset();
				cell.paused = false;
				continue;
			}

			const std::shared_ptr<biz::Env>& env = envs[i];
			const std::wstring label = std::format(L"环境 {} · {}", env->getIndex(), env->getName());
			if (cell.label != label)
			{
				cell.label = label;
				changed = true;
			}

			HWND target = nullptr;
			for (void* handle : env->getAllToplevelWindows())
			{
				const HWND candidate = static_cast<HWND>(handle);
				if (IsWindow(candidate) && IsWindowVisible(candidate) && !IsIconic(candidate))
				{
					target = candidate;
					break;
				}
			}

			if (!target)
			{
				// 环境暂无可见窗口，回收该格子的线程
				if (m_workers[i])
				{
					changed = true;
				}
				m_workers[i].reset();
				cell.bitmap.reset();
				cell.paused = false;
				continue;
			}

			if (!m_workers[i])
			{
				// 有内容的格子启动一条独立抓图线程
				m_workers[i] = std::make_unique<MonitorWorker>(target);
				if (cell.paused)
				{
					m_workers[i]->setPaused(true);
				}
				changed = true;
			}
			else if (m_workers[i]->target() != target)
			{
				// 环境内切换到另一个窗口时，只更新目标，不重建线程
				m_workers[i]->setTarget(target);
			}
		}
		if (changed)
		{
			invalidateRect();
		}
	}

	void MonitorWindow::checkNewFrames()
	{
		// 仅在确实有新帧 arrived 时请求重绘，避免定时空转刷新
		for (const auto& worker : m_workers)
		{
			if (worker && worker->hasNewFrame())
			{
				invalidateRect();
				return;
			}
		}
	}

	void MonitorWindow::handleClickAt(D2D1_POINT_2F point)
	{
		const UniqueComPtr<ID2D1HwndRenderTarget>& renderTarget = renderContext().renderTarget;
		if (!renderTarget)
		{
			return;
		}
		const D2D1_SIZE_F size = renderTarget->GetSize();
		const float gap = CELL_GAP;
		const float availableWidth = size.width - gap * (COLUMN_COUNT + 1);
		const float availableHeight = size.height - gap * (ROW_COUNT + 1);
		if (availableWidth <= 0.f || availableHeight <= 0.f)
		{
			return;
		}

		float cellWidth = availableWidth / static_cast<float>(COLUMN_COUNT);
		float cellHeight = cellWidth * 3.f / 4.f;
		if (cellHeight * static_cast<float>(ROW_COUNT) > availableHeight)
		{
			cellHeight = availableHeight / static_cast<float>(ROW_COUNT);
			cellWidth = cellHeight * 4.f / 3.f;
		}
		const float gridWidth = cellWidth * static_cast<float>(COLUMN_COUNT) + gap * (COLUMN_COUNT + 1);
		const float gridHeight = cellHeight * static_cast<float>(ROW_COUNT) + gap * (ROW_COUNT + 1);
		const float originX = (size.width - gridWidth) * 0.5f;
		const float originY = (size.height - gridHeight) * 0.5f;

		for (std::size_t i = 0; i < CELL_COUNT; ++i)
		{
			const std::size_t column = i % COLUMN_COUNT;
			const std::size_t row = i / COLUMN_COUNT;
			const float left = originX + gap + static_cast<float>(column) * (cellWidth + gap);
			const float top = originY + gap + static_cast<float>(row) * (cellHeight + gap);
			if (point.x >= left && point.x <= left + cellWidth &&
			    point.y >= top && point.y <= top + cellHeight)
			{
				toggleCell(i);
				return;
			}
		}
	}

	void MonitorWindow::toggleCell(std::size_t index)
	{
		// 只有格子当前有监控内容（存在抓图线程）时点击才生效
		if (index >= m_cells.size() || !m_workers[index])
		{
			return;
		}
		const bool paused = !m_cells[index].paused;
		m_cells[index].paused = paused;
		m_workers[index]->setPaused(paused);
		invalidateRect();
	}

	void MonitorWindow::draw(const RenderContext& renderCtx)
	{
		const UniqueComPtr<ID2D1HwndRenderTarget>& renderTarget = renderCtx.renderTarget;
		const UniqueComPtr<ID2D1SolidColorBrush>& solidBrush = renderCtx.brush;
		const D2D1_SIZE_F clientSize = renderTarget->GetSize();
		if (clientSize.width <= 0.f || clientSize.height <= 0.f)
		{
			return;
		}

		// 从各格子的抓图线程取最新帧并同步到 D2D 位图；没有新帧时保留上一帧
		for (std::size_t i = 0; i < CELL_COUNT; ++i)
		{
			MonitorWorker* worker = m_workers[i].get();
			if (!worker)
			{
				continue;
			}
			UINT width = 0;
			UINT height = 0;
			std::vector<std::byte> pixels;
			if (worker->takeFrame(width, height, pixels))
			{
				updateBitmap(renderTarget.get(), m_cells[i], width, height, pixels);
			}
		}

		solidBrush->SetColor(D2D1::ColorF(0x1e1e1e));
		renderTarget->FillRectangle(D2D1::RectF(0.f, 0.f, clientSize.width, clientSize.height), solidBrush);

		const float gap = CELL_GAP;
		const float availableWidth = clientSize.width - gap * (COLUMN_COUNT + 1);
		const float availableHeight = clientSize.height - gap * (ROW_COUNT + 1);
		if (availableWidth <= 0.f || availableHeight <= 0.f)
		{
			return;
		}

		// 格子严格保持 4:3，优先用满宽度；高度不足时按高度反推，并整体居中
		float cellWidth = availableWidth / static_cast<float>(COLUMN_COUNT);
		float cellHeight = cellWidth * 3.f / 4.f;
		if (cellHeight * static_cast<float>(ROW_COUNT) > availableHeight)
		{
			cellHeight = availableHeight / static_cast<float>(ROW_COUNT);
			cellWidth = cellHeight * 4.f / 3.f;
		}
		const float gridWidth = cellWidth * static_cast<float>(COLUMN_COUNT) + gap * (COLUMN_COUNT + 1);
		const float gridHeight = cellHeight * static_cast<float>(ROW_COUNT) + gap * (ROW_COUNT + 1);
		const float originX = (clientSize.width - gridWidth) * 0.5f;
		const float originY = (clientSize.height - gridHeight) * 0.5f;
		constexpr float LABEL_HEIGHT = 22.f;

		for (std::size_t i = 0; i < CELL_COUNT; ++i)
		{
			const std::size_t column = i % COLUMN_COUNT;
			const std::size_t row = i / COLUMN_COUNT;
			const D2D1_RECT_F cellRect = D2D1::RectF(
				originX + gap + static_cast<float>(column) * (cellWidth + gap),
				originY + gap + static_cast<float>(row) * (cellHeight + gap),
				originX + gap + static_cast<float>(column) * (cellWidth + gap) + cellWidth,
				originY + gap + static_cast<float>(row) * (cellHeight + gap) + cellHeight);

			solidBrush->SetColor(D2D1::ColorF(0x2d2d2d));
			renderTarget->FillRectangle(cellRect, solidBrush);

			const MonitorCell& cell = m_cells[i];
			if (cell.bitmap)
			{
				const D2D1_SIZE_F imageSize = cell.bitmap->GetSize();
				if (imageSize.width > 0.f && imageSize.height > 0.f)
				{
					const float scale = std::min(cellWidth / imageSize.width, cellHeight / imageSize.height);
					const float drawWidth = imageSize.width * scale;
					const float drawHeight = imageSize.height * scale;
					const D2D1_RECT_F destRect = D2D1::RectF(
						cellRect.left + (cellWidth - drawWidth) * 0.5f,
						cellRect.top + (cellHeight - drawHeight) * 0.5f,
						cellRect.left + (cellWidth + drawWidth) * 0.5f,
						cellRect.top + (cellHeight + drawHeight) * 0.5f);
					renderTarget->DrawBitmap(cell.bitmap.get(), destRect,
					                         1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
				}
			}
			else
			{
				solidBrush->SetColor(D2D1::ColorF(0xaaaaaa));
				renderTarget->DrawTextW(L"该环境暂无可见窗口",
				                        static_cast<UINT>(std::wstring_view{L"该环境暂无可见窗口"}.size()),
				                        app().textFormat().pTipsFormat,
				                        cellRect, solidBrush);
			}

			// 暂停时在画面中央盖上“已暂停”
			if (cell.paused)
			{
				solidBrush->SetColor(D2D1::ColorF(0x000000, 0.55f));
				renderTarget->FillRectangle(cellRect, solidBrush);

				constexpr std::wstring_view PAUSED_TEXT = L"已暂停";
				const D2D1_RECT_F pausedRect = D2D1::RectF(
					cellRect.left, cellRect.top,
					cellRect.right, cellRect.bottom - LABEL_HEIGHT);
				solidBrush->SetColor(D2D1::ColorF(0xffffff));
				IDWriteTextFormat* textFormat = m_pausedFormat
					? m_pausedFormat.get()
					: app().textFormat().pTitleFormat.get();
				renderTarget->DrawTextW(PAUSED_TEXT.data(), static_cast<UINT>(PAUSED_TEXT.size()),
				                        textFormat,
				                        pausedRect, solidBrush,
				                        D2D1_DRAW_TEXT_OPTIONS_NONE,
				                        DWRITE_MEASURING_MODE_NATURAL);
			}

			const D2D1_RECT_F labelRect = D2D1::RectF(
				cellRect.left + 2.f, cellRect.bottom - LABEL_HEIGHT - 2.f,
				cellRect.right - 2.f, cellRect.bottom - 2.f);
			solidBrush->SetColor(D2D1::ColorF(0x000000, 0.65f));
			renderTarget->FillRectangle(labelRect, solidBrush);
			solidBrush->SetColor(D2D1::ColorF(0xffffff));
			if (!cell.label.empty())
			{
				renderTarget->DrawTextW(cell.label.data(), static_cast<UINT>(cell.label.size()),
				                        app().textFormat().pTipsFormat, labelRect, solidBrush);
			}
			else
			{
				renderTarget->DrawTextW(L"空位", 2, app().textFormat().pTipsFormat, labelRect, solidBrush);
			}

			solidBrush->SetColor(D2D1::ColorF(0x555555));
			renderTarget->DrawRectangle(cellRect, solidBrush);
		}
	}

	void open_monitor_window()
	{
		if (g_monitorWindow && g_monitorWindow->nativeHandle())
		{
			ShowWindow(g_monitorWindow->nativeHandle(), SW_RESTORE);
			SetForegroundWindow(g_monitorWindow->nativeHandle());
			return;
		}
		g_monitorWindow = std::make_unique<MonitorWindow>();
		g_monitorWindow->show(SW_SHOW);
	}
}
