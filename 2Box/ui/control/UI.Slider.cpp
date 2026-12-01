module UI.Slider;

import "sys_defs.h";
#ifndef _SYS_DEFS_H_
#pragma message("Just for IntelliSense. You should not see this message!")
import "sys_defs.hpp";
#endif

import MainApp;
import UI.Core;

namespace
{
	// 右侧百分比文本占用的宽度
	constexpr float TEXT_WIDTH = 40.f;
	// 轨道最少宽度；不足时隐藏百分比文本，把整条宽度都留给轨道
	constexpr float MIN_TRACK_WIDTH = 40.f;
	// 轨道高度与滑轮半径
	constexpr float TRACK_HEIGHT = 4.f;
	constexpr float KNOB_RADIUS = 6.f;
}

namespace ui
{
	bool Slider::isTextVisible() const
	{
		return size().width >= TEXT_WIDTH + MIN_TRACK_WIDTH;
	}

	void Slider::setValue(float value)
	{
		m_value = std::clamp(value, 0.f, 1.f);
		update();
	}

	void Slider::trackMetrics(float& left, float& right, float& centerY) const
	{
		const auto [width, height] = size();
		left = KNOB_RADIUS;
		right = std::max(isTextVisible() ? width - TEXT_WIDTH : width - KNOB_RADIUS, left + 1.f);
		centerY = height * 0.5f;
	}

	float Slider::valueFromX(float localX) const
	{
		float left{};
		float right{};
		float centerY{};
		trackMetrics(left, right, centerY);
		if (right <= left)
		{
			return m_value;
		}
		return std::clamp((localX - left) / (right - left), 0.f, 1.f);
	}

	void Slider::applyValueFromX(float localX)
	{
		const float newValue = valueFromX(localX);
		if (std::abs(newValue - m_value) < 0.0001f)
		{
			return;
		}
		m_value = newValue;
		update();
		if (m_onChange)
		{
			m_onChange(m_value);
		}
	}

	std::wstring Slider::text() const
	{
		return std::format(L"{}%", static_cast<int>(std::lround(m_value * 100.f)));
	}

	void Slider::onMouseDown(const MouseEvent& e)
	{
		if (e.button != MouseEvent::ButtonType::Left)
		{
			e.accept = false;
			return;
		}
		m_bDragging = true;
		applyValueFromX(e.point.x - getBoundsInOwner().left);
	}

	void Slider::onMouseMove(const MouseEvent& e)
	{
		if (!m_bDragging)
		{
			return;
		}
		applyValueFromX(e.point.x - getBoundsInOwner().left);
	}

	void Slider::onMouseUp(const MouseEvent& e)
	{
		m_bDragging = false;
	}

	void Slider::drawImpl(const RenderContext& renderCtx)
	{
		const UniqueComPtr<ID2D1HwndRenderTarget>& renderTarget = renderCtx.renderTarget;
		const UniqueComPtr<ID2D1SolidColorBrush>& solidBrush = renderCtx.brush;
		const auto [width, height] = size();
		if (width <= 0.f || height <= 0.f)
		{
			return;
		}

		float left{};
		float right{};
		float centerY{};
		trackMetrics(left, right, centerY);

		// 轨道
		solidBrush->SetColor(m_trackColor);
		renderTarget->FillRoundedRectangle(
			D2D1::RoundedRect(D2D1::RectF(left, centerY - TRACK_HEIGHT * 0.5f, right, centerY + TRACK_HEIGHT * 0.5f),
			                  TRACK_HEIGHT * 0.5f, TRACK_HEIGHT * 0.5f),
			solidBrush.get());

		// 已选中部分
		const float knobX = left + (right - left) * m_value;
		if (knobX > left + 0.5f)
		{
			solidBrush->SetColor(m_fillColor);
			renderTarget->FillRoundedRectangle(
				D2D1::RoundedRect(D2D1::RectF(left, centerY - TRACK_HEIGHT * 0.5f, knobX, centerY + TRACK_HEIGHT * 0.5f),
				                  TRACK_HEIGHT * 0.5f, TRACK_HEIGHT * 0.5f),
				solidBrush.get());
		}

		// 滑轮：白色圆点加一圈主题色描边
		solidBrush->SetColor(m_knobColor);
		renderTarget->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, centerY), KNOB_RADIUS, KNOB_RADIUS), solidBrush.get());
		solidBrush->SetColor(m_fillColor);
		renderTarget->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, centerY), KNOB_RADIUS, KNOB_RADIUS), solidBrush.get(), 1.4f);

		// 右侧百分比文本（空间不足时不绘制，避免文字压到轨道上）
		if (isTextVisible())
		{
			const std::wstring valueText = text();
			IDWriteTextFormat* const textFormat = app().textFormat().pTipsFormat;
			const DWRITE_TEXT_ALIGNMENT oldAlignment = textFormat->GetTextAlignment();
			textFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
			solidBrush->SetColor(m_textColor);
			renderTarget->DrawTextW(valueText.data(), static_cast<UINT32>(valueText.size()), textFormat,
			                        D2D1::RectF(width - TEXT_WIDTH, 0.f, width, height), solidBrush.get());
			textFormat->SetTextAlignment(oldAlignment);
		}
	}
}
