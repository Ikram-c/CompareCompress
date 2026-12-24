/**
 * @file test_jpeg_info.cpp
 * @brief JPEG header parsing, quality estimation, sniffing, size limits and resampling.
 *
 * OpenCV's JPEG encoder (libjpeg-turbo) uses the IJG Annex-K tables and the
 * exact IJG quality scaling, so the estimator must recover the quality exactly.
 */
#include "core/config.h"
#include "core/image.h"
#include "core/jpeg_info.h"
#include "test_util.h"

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace cc;

namespace {

/** @brief A 96x64 test JPEG at the given IJG quality (4:2:0 up to q90, 4:4:4 above). */
std::vector<uint8_t> make_jpeg(int quality)
{
  const int W = 96;
  const int H = 64;
  cv::Mat bgr(H, W, CV_8UC3);
  for(int y = 0; y < H; ++y)
  {
    for(int x = 0; x < W; ++x)
    {
      cv::Vec3b& p = bgr.at<cv::Vec3b>(y, x);
      p[2] = static_cast<uint8_t>(x * 2);
      p[1] = static_cast<uint8_t>(y * 3);
      p[0] = static_cast<uint8_t>((x * y) & 0xFF);
    }
  }
  const int sampling = quality <= 90 ? cv::IMWRITE_JPEG_SAMPLING_FACTOR_420 : cv::IMWRITE_JPEG_SAMPLING_FACTOR_444;
  std::vector<uint8_t> out;
  cv::imencode(".jpg", bgr, out, {cv::IMWRITE_JPEG_QUALITY, quality, cv::IMWRITE_JPEG_SAMPLING_FACTOR, sampling});
  return out;
}

/** @brief Signature detection on synthetic headers. */
void check_sniffing()
{
  const uint8_t png_sig[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0};
  CHECK(!parse_jpeg_info(png_sig, sizeof png_sig).ok);
  CHECK(sniff_bytes(png_sig, sizeof png_sig) == FileKind::PNG);
  const uint8_t webp[] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'E', 'B', 'P', 'V', 'P', '8', ' '};
  CHECK(sniff_bytes(webp, sizeof webp) == FileKind::WebP);
  const uint8_t mp4[] = {0, 0, 0, 0x18, 'f', 't', 'y', 'p', 'i', 's', 'o', 'm', 0, 0, 0, 0};
  CHECK(sniff_bytes(mp4, sizeof mp4) == FileKind::Video);
  const uint8_t avif[] = {0, 0, 0, 0x1c, 'f', 't', 'y', 'p', 'a', 'v', 'i', 'f', 0, 0, 0, 0};
  CHECK(sniff_bytes(avif, sizeof avif) == FileKind::AVIF);
  const uint8_t heic[] = {0, 0, 0, 0x1c, 'f', 't', 'y', 'p', 'h', 'e', 'i', 'c', 0, 0, 0, 0};
  CHECK(sniff_bytes(heic, sizeof heic) == FileKind::HEIF);
  const uint8_t mkv[] = {0x1A, 0x45, 0xDF, 0xA3, 0, 0, 0, 0};
  CHECK(sniff_bytes(mkv, sizeof mkv) == FileKind::Video);
  const char* html = "  <!DOCTYPE html><html>";
  CHECK(sniff_bytes(reinterpret_cast<const uint8_t*>(html), std::strlen(html)) == FileKind::HTML);
  const uint8_t junk[] = {1, 2, 3, 4, 5, 6, 7, 8};
  CHECK(sniff_bytes(junk, sizeof junk, "mov") == FileKind::Video); /* extension hint */
  CHECK(sniff_bytes(junk, sizeof junk, "txt") == FileKind::Unknown);
  CHECK(sniff_bytes(nullptr, 0) == FileKind::Unknown);
}

/** @brief True when decoding `file` is refused with a message that names limits.max_image_pixels. */
bool refused_by_pixel_cap(const std::vector<uint8_t>& file, uint64_t max_pixels)
{
  Image out;
  const LoadResult r = decode_image(file.data(), file.size(), {65536, max_pixels}, out);
  return !r.ok && !out.valid() && r.error.find("limits.max_image_pixels") != std::string::npos;
}

/** @brief Every format accepts exactly max_pixels and refuses one pixel more. */
void check_pixel_cap()
{
  const int W = 96;
  const int H = 64;
  const uint64_t area = 96U * 64U;
  for(const char* ext : {".jpg", ".png", ".webp", ".gif", ".bmp", ".tiff"})
  {
    if(!cv::haveImageWriter(ext))
    {
      std::printf("OpenCV cannot write %s here; skipping it\n", ext);
      continue;
    }
    std::vector<uint8_t> file;
    CHECK(cv::imencode(ext, cv::Mat(H, W, CV_8UC3, cv::Scalar(10, 20, 30)), file));
    Image im;
    CHECK(decode_image(file.data(), file.size(), {W, area}, im).ok);
    CHECK(im.w == W && im.h == H);
    CHECK(refused_by_pixel_cap(file, area - 1));
  }
}

/** @brief A TIFF directory that claims 12000x12000 and has no pixel data. */
std::vector<uint8_t> tiff_header(bool little_endian, bool big_tiff)
{
  std::vector<uint8_t> f;
  const auto put = [&](uint64_t v, int bytes) {
    for(int i = 0; i < bytes; ++i)
    {
      f.push_back(static_cast<uint8_t>(v >> (8 * (little_endian ? i : bytes - 1 - i))));
    }
  };
  f.assign(2, little_endian ? 'I' : 'M');
  put(big_tiff ? 43 : 42, 2);
  if(big_tiff)
  {
    put(8, 2); /* offset size */
    put(0, 2);
  }
  put(big_tiff ? 16 : 8, big_tiff ? 8 : 4); /* directory offset */
  put(2, big_tiff ? 8 : 2);                 /* entry count */
  put(256, 2);                              /* ImageWidth as SHORT, padded to the field size */
  put(3, 2);
  put(1, big_tiff ? 8 : 4);
  put(12000, 2);
  put(0, big_tiff ? 6 : 2);
  put(257, 2); /* ImageLength as LONG (LONG8 in a BigTIFF) */
  put(big_tiff ? 16 : 4, 2);
  put(1, big_tiff ? 8 : 4);
  put(12000, big_tiff ? 8 : 4);
  return f;
}

/**
 * @brief Oversized images are refused from the header alone: these files hold
 * no pixels, so a decoder that ran first would report a different error.
 */
void check_refused_before_decoding()
{
  const uint64_t cap = 100000000; /* 12000 x 12000 is within the edge limit but above this */
  const std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 0x2E, 0xE0, 0, 0, 0x2E, 0xE0};
  CHECK(refused_by_pixel_cap(png, cap));
  const std::vector<uint8_t> gif = {'G', 'I', 'F', '8', '9', 'a', 0xE0, 0x2E, 0xE0, 0x2E, 0, 0, 0};
  CHECK(refused_by_pixel_cap(gif, cap));
  for(const bool little_endian : {true, false})
  {
    for(const bool big_tiff : {true, false})
    {
      std::vector<uint8_t> tiff = tiff_header(little_endian, big_tiff);
      CHECK(sniff_bytes(tiff.data(), tiff.size()) == FileKind::TIFF);
      CHECK(refused_by_pixel_cap(tiff, cap));
      /* cut anywhere, the header is read without leaving the buffer and nothing is decoded */
      while(tiff.size() > 1)
      {
        tiff.pop_back();
        Image out;
        const std::vector<uint8_t> exact(tiff);
        CHECK(!decode_image(exact.data(), exact.size(), {65536, cap}, out).ok);
      }
    }
  }
}

/** @brief Resampling keeps size and roughly preserves a flat colour. */
void check_resampling()
{
  const Image flat = Image::blank(40, 30, 200);
  const Image small = resample(flat, 20, 15);
  CHECK(small.w == 20 && small.h == 15);
  CHECK(std::abs(static_cast<int>(small.px(5, 5)[0]) - 200) <= 1);
  const Image cover = fit_cover(flat, 10, 10);
  CHECK(cover.w == 10 && cover.h == 10);
  CHECK(!resample(flat, 0, 10).valid());
  CHECK(!Image::blank(0, 5).valid());
}

} // namespace

int main()
{
  const Config& cfg = default_config();
  for(const int q : {10, 35, 50, 75, 85, 92, 100})
  {
    const std::vector<uint8_t> jpg = make_jpeg(q);
    CHECK(sniff_bytes(jpg.data(), jpg.size()) == FileKind::JPEG);
    const JpegInfo info = parse_jpeg_info(jpg.data(), jpg.size());
    CHECK(info.ok);
    CHECK(info.width == 96 && info.height == 64);
    CHECK(info.components == 3);
    CHECK(!info.progressive);
    CHECK(info.quant_tables >= 2);
    CHECK(info.quality == q);
    CHECK(info.table_fit_error < 0.5f);
    /* make_jpeg() subsamples chroma (4:2:0) up to quality 90 and uses 4:4:4 above */
    CHECK_EQ_STR(info.subsampling, q <= 90 ? "4:2:0" : "4:4:4");
    CHECK(info.scans == 1);
    CHECK(info.has_jfif);
    CHECK(info.summary(cfg.metrics.custom_table_fit_error_pct).find("baseline JPEG") == 0);

    /* the decoder round-trips through the image loader */
    Image im;
    const StillLimits limits = {cfg.limits.max_image_edge_px, cfg.limits.max_image_pixels};
    const LoadResult r = decode_image(jpg.data(), jpg.size(), limits, im);
    CHECK(r.ok);
    CHECK(im.w == 96 && im.h == 64);
    CHECK(im.px(0, 0)[3] == kOpaqueAlpha);

    /* the edge limit is enforced by every decoder */
    Image refused;
    const LoadResult limited = decode_image(jpg.data(), jpg.size(), {32, limits.max_pixels}, refused);
    CHECK(!limited.ok);
    CHECK(!limited.error.empty());
  }
  check_sniffing();
  check_pixel_cap();
  check_refused_before_decoding();
  check_resampling();
  return test_summary("test_jpeg_info");
}
