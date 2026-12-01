export module UI.Slider;

import "sys_defs.h";
import std;
import UI.Core;

namespace ui
{
	// 0.0 ~ 1.0 的数值调节滑轮：左侧轨道 + 右侧百分比文本，支持点击与拖动
	export class Slider final : public ControlBase
	{
	public:
		template <typename... Args>
		explicit Slider(Args&&... args) noexcept : ControlBase(std::forward<Args>(args)...)
		{
		}

		void setValue(float value);
		float value() const noexcept { return m_value; }

		void setOnChange(std::function<void(float)> callback) { m_onChange = std::move(callback); }

		void setTrackColor(const D2D1_COLOR_F& color) { m_trackColor = color; }
		void setFillColor(const D2D1_COLOR_F& color) { m_fillColor = color; }
		void setKnobColor(const D2D1_COLOR_F& color) { m_knobColor = color; }
		void setTextColor(const D2D1_COLOR_F& color) { m_textColor = color; }

	protected:
		virtual void drawImpl(const RenderContext& renderCtx) override;
		virtual void onMouseDown(const MouseEvent& e) override;
		virtual void onMouseMove(const MouseEvent& e) override;
		virtual void onMouseUp(const MouseEvent& e) override;

	private:
		float valueFromX(float localX) const;
		void applyValueFromX(float localX);
		void trackMetrics(float& left, float& right, float& centerY) const;
		bool isTextVisible() const;
		std::wstring text() const;

	private:
		float m_value{1.f};
		bool m_bDragging{false};
		std::function<void(float)> m_onChange;
		D2D1_COLOR_F m_trackColor{D2D1::ColorF(0xe0e0e0)};
		D2D1_COLOR_F m_fillColor{D2D1::ColorF(0x0078d4)};
		D2D1_COLOR_F m_knobColor{D2D1::ColorF(0xffffff)};
		D2D1_COLOR_F m_textColor{D2D1::ColorF(0x666666)};
	};
}
