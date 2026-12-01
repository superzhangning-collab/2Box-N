export module UI.MonitorWindow;

import "sys_defs.h";
import std;
import UI.Core;

namespace ui
{
	struct MonitorCell
	{
		std::wstring label;
		UniqueComPtr<ID2D1Bitmap> bitmap;
		bool paused{false};
	};

	// 每个有内容的格子对应一条抓图线程（在 UI.MonitorWindow.cpp 中定义）
	class MonitorWorker;
	// 覆盖客户区的透明点击层（在 UI.MonitorWindow.cpp 中定义）
	class MonitorClickLayer;

	export class MonitorWindow final : public WindowBase
	{
	public:
		MonitorWindow();
		virtual ~MonitorWindow();

	public:
		virtual HResult onCreateDeviceResources(ID2D1HwndRenderTarget* renderTarget) override;
		virtual void onDiscardDeviceResources() override;
		virtual void draw(const RenderContext& renderCtx) override;
		virtual void onResize(float width, float height) override;

	protected:
		virtual void onBeforeWindowDestroy() override;

	private:
		friend class MonitorClickLayer;
		void syncEnvironments();
		void checkNewFrames();
		void stopAllWorkers();
		void handleClickAt(D2D1_POINT_2F point);
		void toggleCell(std::size_t index);
		void updateBitmap(ID2D1HwndRenderTarget* renderTarget, MonitorCell& cell,
		                  UINT width, UINT height, const std::vector<std::byte>& pixels);

	private:
		std::stop_source m_stopSource;
		std::array<MonitorCell, 10> m_cells;
		std::array<std::unique_ptr<MonitorWorker>, 10> m_workers;
		std::unique_ptr<MonitorClickLayer> m_clickLayer;
		UniqueComPtr<IDWriteTextFormat> m_pausedFormat;
	};

	// 打开（或激活）监控窗口
	export void open_monitor_window();
}
