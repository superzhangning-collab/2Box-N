module;

#define NOMINMAX
// WIC 需要先包含 windows.h
#include <windows.h>
#include <wincodec.h>
#include "res/resource.h"

#pragma comment(lib, "windowscodecs.lib")

module UI.Core;

import "sys_defs.h";
#ifndef _SYS_DEFS_H_
#pragma message("Just for IntelliSense. You should not see this message!")
import "sys_defs.hpp";
#endif

import std;

namespace ui
{
	namespace
	{
		// 背景图片副本固定存放在数据目录下的该文件名（保留原扩展名）
		constexpr std::wstring_view BACKGROUND_FILE_STEM = L"background";

		// 使用内嵌资源时的路径标记，仅用于标识当前已有背景图，不对应磁盘文件
		constexpr std::wstring_view EMBEDDED_BACKGROUND_PATH = L"<内置默认背景>";

		// Contain 模式下图片四周留白区域的底色
		constexpr std::uint32_t BACKGROUND_BACK_COLOR = 0xF3F3F3;
		// 小图是否允许放大到填满窗口；设为 false 时小图保持原始尺寸居中（仅对 Contain/Cover 生效）
		constexpr bool BACKGROUND_ALLOW_UPSCALE = true;

		struct BackgroundImageState
		{
			std::wstring path;
			// 解码后的图片源，保留它以便设备资源重建时重新创建 D2D 位图
			UniqueComPtr<IWICFormatConverter> wicSource;
			UniqueComPtr<ID2D1Bitmap> bitmap;
			// 运行时缩放方式与不透明度，由界面按钮/滑轮修改
			BackgroundFitMode fitMode{BackgroundFitMode::Stretch};
			// 默认不透明度 85%：图片够清楚，面板白膜仍留一点保证文字可读
			float opacity{0.85f};
	};

		BackgroundImageState g_backgroundImageState{};

		// 把 WIC 位图源完整解码到内存并转成 D2D 可直接使用的像素格式
		std::optional<UniqueComPtr<IWICFormatConverter>> convert_wic_source(IWICBitmapSource* source)
		{
			try
			{
				UniqueComPtr<IWICImagingFactory> factory;
				if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
				                           __uuidof(IWICImagingFactory), reinterpret_cast<void**>(&factory))))
				{
					return std::nullopt;
				}

				// 完整解码到内存，避免运行期间一直占用图片文件或资源句柄
				UniqueComPtr<IWICBitmap> wicBitmap;
				if (FAILED(factory->CreateBitmapFromSource(source, WICBitmapCacheOnLoad, &wicBitmap)))
				{
					return std::nullopt;
				}

				UniqueComPtr<IWICFormatConverter> converter;
				if (FAILED(factory->CreateFormatConverter(&converter)))
				{
					return std::nullopt;
				}
				if (FAILED(converter->Initialize(wicBitmap.get(), GUID_WICPixelFormat32bppPBGRA,
				                                 WICBitmapDitherTypeNone, nullptr, 0.f, WICBitmapPaletteTypeCustom)))
				{
					return std::nullopt;
				}
				return std::optional<UniqueComPtr<IWICFormatConverter>>{std::move(converter)};
			}
			catch (...)
			{
				return std::nullopt;
			}
		}

		std::optional<UniqueComPtr<IWICFormatConverter>> decode_image_file(std::wstring_view imagePath)
		{
			const std::wstring path{imagePath};
			try
			{
				UniqueComPtr<IWICImagingFactory> factory;
				if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
				                           __uuidof(IWICImagingFactory), reinterpret_cast<void**>(&factory))))
				{
					return std::nullopt;
				}

				UniqueComPtr<IWICBitmapDecoder> decoder;
				if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
				                                              WICDecodeMetadataCacheOnDemand, &decoder)))
				{
					return std::nullopt;
				}

				UniqueComPtr<IWICBitmapFrameDecode> frame;
				if (FAILED(decoder->GetFrame(0, &frame)))
				{
					return std::nullopt;
				}
				return convert_wic_source(frame.get());
			}
			catch (...)
			{
				return std::nullopt;
			}
		}

		// 从 exe 的 RCDATA 资源中解码默认背景图
		std::optional<UniqueComPtr<IWICFormatConverter>> decode_default_background_resource()
		{
			const HRSRC resource = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_DEFAULT_BACKGROUND), RT_RCDATA);
			if (!resource)
			{
				return std::nullopt;
			}
			const HGLOBAL handle = LoadResource(nullptr, resource);
			const DWORD size = SizeofResource(nullptr, resource);
			void* const data = handle ? LockResource(handle) : nullptr;
			if (!data || size == 0)
			{
				return std::nullopt;
			}

			try
			{
				UniqueComPtr<IWICImagingFactory> factory;
				if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
				                           __uuidof(IWICImagingFactory), reinterpret_cast<void**>(&factory))))
				{
					return std::nullopt;
				}

				UniqueComPtr<IWICStream> stream;
				if (FAILED(factory->CreateStream(&stream)) ||
				    FAILED(stream->InitializeFromMemory(static_cast<BYTE*>(data), size)))
				{
					return std::nullopt;
				}

				UniqueComPtr<IWICBitmapDecoder> decoder;
				if (FAILED(factory->CreateDecoderFromStream(stream.get(), nullptr,
				                                            WICDecodeMetadataCacheOnDemand, &decoder)))
				{
					return std::nullopt;
				}

				UniqueComPtr<IWICBitmapFrameDecode> frame;
				if (FAILED(decoder->GetFrame(0, &frame)))
				{
					return std::nullopt;
				}
				return convert_wic_source(frame.get());
			}
			catch (...)
			{
				return std::nullopt;
			}
		}

		bool is_background_file_name(const std::wstring& fileName)
		{
			if (fileName.size() <= BACKGROUND_FILE_STEM.size())
			{
				return false;
			}
			if (fileName.compare(0, BACKGROUND_FILE_STEM.size(), BACKGROUND_FILE_STEM) != 0)
			{
				return false;
			}
			return fileName[BACKGROUND_FILE_STEM.size()] == L'.';
		}

		std::vector<std::filesystem::path> find_background_files(std::wstring_view dataDir)
		{
			namespace fs = std::filesystem;
			std::vector<fs::path> result;
			try
			{
				for (const fs::directory_entry& entry : fs::directory_iterator(fs::path{dataDir}))
				{
					if (!entry.is_regular_file())
					{
						continue;
					}
					if (is_background_file_name(entry.path().filename().native()))
					{
						result.push_back(entry.path());
					}
				}
			}
			catch (...)
			{
			}
			return result;
		}
	}

	bool validate_image_file(std::wstring_view imagePath)
	{
		return decode_image_file(imagePath).has_value();
	}

	std::optional<std::wstring> import_background_image(std::wstring_view dataDir, std::wstring_view sourceImagePath)
	{
		namespace fs = std::filesystem;
		const fs::path source{sourceImagePath};
		const fs::path dataDirPath{dataDir};
		std::optional<fs::path> tempPath;
		try
		{
			if (!fs::is_regular_file(source))
			{
				return std::nullopt;
			}
			const std::wstring extension = source.extension().native();
			if (extension.empty())
			{
				return std::nullopt;
			}

			fs::create_directories(dataDirPath);
			const fs::path target = dataDirPath / (std::wstring{BACKGROUND_FILE_STEM} + extension);
			const fs::path temp = dataDirPath / (std::wstring{BACKGROUND_FILE_STEM} + extension + L".tmp");
			tempPath = temp;

			fs::remove(temp);
			fs::copy_file(source, temp, fs::copy_options::overwrite_existing);
			// 删除数据目录下旧的背景图片副本（扩展名可能不同）
			for (const fs::path& old : find_background_files(dataDir))
			{
				if (old != temp)
				{
					fs::remove(old);
				}
			}
			fs::rename(temp, target);
			tempPath.reset();
			return target.filename().native();
		}
		catch (...)
		{
			if (tempPath.has_value())
			{
				try
				{
					fs::remove(tempPath.value());
				}
				catch (...)
				{
				}
			}
			return std::nullopt;
		}
	}

	void remove_background_image_files(std::wstring_view dataDir)
	{
		namespace fs = std::filesystem;
		for (const fs::path& path : find_background_files(dataDir))
		{
			try
			{
				fs::remove(path);
			}
			catch (...)
			{
			}
		}
	}

	bool set_app_background_image(std::wstring_view imagePath)
	{
		clear_app_background_image();
		std::optional<UniqueComPtr<IWICFormatConverter>> source = decode_image_file(imagePath);
		if (!source.has_value())
		{
			return false;
		}
		g_backgroundImageState.path = std::wstring{imagePath};
		g_backgroundImageState.wicSource = std::move(source.value());
		return true;
	}

	bool set_default_app_background_image()
	{
		clear_app_background_image();
		std::optional<UniqueComPtr<IWICFormatConverter>> source = decode_default_background_resource();
		if (!source.has_value())
		{
			return false;
		}
		g_backgroundImageState.path = std::wstring{EMBEDDED_BACKGROUND_PATH};
		g_backgroundImageState.wicSource = std::move(source.value());
		return true;
	}

	void clear_app_background_image()
	{
		g_backgroundImageState.bitmap.reset();
		g_backgroundImageState.wicSource.reset();
		g_backgroundImageState.path.clear();
	}

	bool has_app_background_image()
	{
		return !g_backgroundImageState.path.empty() && g_backgroundImageState.wicSource;
	}

	BackgroundFitMode background_fit_mode()
	{
		return g_backgroundImageState.fitMode;
	}

	void set_background_fit_mode(BackgroundFitMode mode)
	{
		g_backgroundImageState.fitMode = mode;
	}

	BackgroundFitMode cycle_background_fit_mode()
	{
		BackgroundFitMode& mode = g_backgroundImageState.fitMode;
		switch (mode)
		{
		case BackgroundFitMode::Contain:
			mode = BackgroundFitMode::Cover;
			break;
		case BackgroundFitMode::Cover:
			mode = BackgroundFitMode::Stretch;
			break;
		default:
			mode = BackgroundFitMode::Contain;
			break;
		}
		return mode;
	}

	std::wstring_view background_fit_mode_name(BackgroundFitMode mode)
	{
		switch (mode)
		{
		case BackgroundFitMode::Contain:
			return L"完整显示";
		case BackgroundFitMode::Cover:
			return L"裁剪铺满";
		default:
			return L"拉伸铺满";
		}
	}

	float background_opacity()
	{
		return g_backgroundImageState.opacity;
	}

	void set_background_opacity(float opacity)
	{
		g_backgroundImageState.opacity = std::clamp(opacity, 0.f, 1.f);
	}

	std::wstring background_opacity_text()
	{
		const int percent = static_cast<int>(std::lround(g_backgroundImageState.opacity * 100.f));
		return std::format(L"{}%", percent);
	}

	void reset_app_background_device_resources()
	{
		g_backgroundImageState.bitmap.reset();
	}

	void draw_app_background(const RenderContext& renderCtx, const D2D1_RECT_F& contentRect)
	{
		if (!has_app_background_image())
		{
			return;
		}

		const UniqueComPtr<ID2D1HwndRenderTarget>& renderTarget = renderCtx.renderTarget;
		if (!renderTarget)
		{
			return;
		}

		// D2D 位图依赖窗口渲染目标，设备资源重建后需要重新创建
		if (!g_backgroundImageState.bitmap)
		{
			if (FAILED(renderTarget->CreateBitmapFromWicBitmap(g_backgroundImageState.wicSource.get(),
			                                                    &g_backgroundImageState.bitmap)))
			{
				return;
			}
		}

		ID2D1Bitmap* const bitmap = g_backgroundImageState.bitmap.get();
		if (!bitmap)
		{
			return;
		}
		const D2D1_SIZE_F imageSize = bitmap->GetSize();
		const float contentWidth = contentRect.right - contentRect.left;
		const float contentHeight = contentRect.bottom - contentRect.top;
		if (imageSize.width <= 0.f || imageSize.height <= 0.f || contentWidth <= 0.f || contentHeight <= 0.f)
		{
			return;
		}

		// 按当前选定的缩放方式计算目标矩形，并让图片在内容区域居中
		const BackgroundFitMode fitMode = g_backgroundImageState.fitMode;
		D2D1_RECT_F destRect = contentRect;
		if (fitMode != BackgroundFitMode::Stretch)
		{
			float scale = fitMode == BackgroundFitMode::Cover
				              ? std::max(contentWidth / imageSize.width, contentHeight / imageSize.height)
				              : std::min(contentWidth / imageSize.width, contentHeight / imageSize.height);
			if (!BACKGROUND_ALLOW_UPSCALE)
			{
				scale = std::min(scale, 1.f);
			}
			const float drawWidth = imageSize.width * scale;
			const float drawHeight = imageSize.height * scale;
			destRect = D2D1::RectF(
				contentRect.left + (contentWidth - drawWidth) * 0.5f,
				contentRect.top + (contentHeight - drawHeight) * 0.5f,
				contentRect.left + (contentWidth + drawWidth) * 0.5f,
				contentRect.top + (contentHeight + drawHeight) * 0.5f);
		}

		renderTarget->PushAxisAlignedClip(contentRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
		if (fitMode == BackgroundFitMode::Contain)
		{
			// 只有 Contain 会留白，先用底色铺底，避免露出未清理的像素
			renderCtx.brush->SetColor(D2D1::ColorF(BACKGROUND_BACK_COLOR));
			renderTarget->FillRectangle(contentRect, renderCtx.brush.get());
		}
		// 不透明度：100% 时走无 alpha 的重载，避免多一层混合让图片发灰
		const float opacity = g_backgroundImageState.opacity;
		if (opacity <= 0.f)
		{
			renderTarget->PopAxisAlignedClip();
			return;
		}
		if (opacity >= 0.999f)
		{
			renderTarget->DrawBitmap(bitmap, destRect, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
		}
		else
		{
			renderTarget->DrawBitmap(bitmap, destRect, opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
		}
		renderTarget->PopAxisAlignedClip();
	}
}
