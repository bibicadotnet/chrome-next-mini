# Chrome++ Next Mini

Bản portable tối giản, dựa trên logic có sẵn từ [Chrome++ Next](https://github.com/Bush2021/chrome_plus). Chỉ giữ tính năng Portable, bỏ phần lớn tính năng nâng cao của bản gốc.

## Cài đặt

Tải `edge_portable-*.zip` ở trang [Releases](https://github.com/bibicadotnet/chrome-next-mini/releases/latest), giải nén.

- Chrome / Chromium / Brave / Helium / Vivaldi / Cốc Cốc / Catsxp / Yandex: chép `chrome++.ini` và `version.dll` vào cùng thư mục chứa file `.exe` của trình duyệt đó (`chrome.exe`, `brave.exe`, `browser.exe`... tuỳ trình duyệt).

- Edge: chép `chrome++.ini`, `setdll-x64.exe`, `version.dll` vào cùng thư mục với `msedge.exe`, mở PowerShell tại đó, chạy:
```
./setdll-x64.exe /d:version.dll msedge.exe
```

## Cảnh báo

- Phương pháp patch để chạy ở chế độ di động, Microsoft Defender Antivirus đôi khi có thể nhận diện nhầm nó là một phần mềm độc hại (thường sau 3-7 ngày, khi Microsoft cập nhập dữ liệu, sẽ hết cảnh báo)
- Các nội dung video, âm thanh có áp dụng kiểm tra bản quyền DRM như Netfix, Spotify sẽ không chạy được.

## Cấu hình (`chrome++.ini`)

Mặc định:
```ini
[general]
data_dir=%app%\..\Data
cache_dir=%app%\..\Cache
extensions_dir=%app%\..\Extensions
command_line=--no-first-run --no-default-browser-check
ignore_policies=0
policy_key=Portable
```

Cách cấu hình

| Dòng | Dùng để làm gì |
|---|---|
| `data_dir`, `cache_dir` | Thư mục lưu dữ liệu và cache (nên để mặc định).|
| `extensions_dir` | Thư mục chứa các extension cài ngoài (tải thủ công, không qua Store) muốn mang theo khi đổi máy (nên để mặc định). Hướng dẫn chi tiết bên dưới. |
| `command_line` | Thêm tham số khởi chạy cho trình duyệt, cách nhau bằng dấu cách, ví dụ `--lang=vi --no-first-run`. Không cần đặt trong ngoặc kép dù giá trị có khoảng trắng. |
| `ignore_policies` | Đặt `1` nếu muốn bản portable này hoàn toàn không bị ảnh hưởng bởi các cấu hình regedit (policy) có sẵn trên máy. |
| `policy_key` | Đặt tên riêng (ví dụ `Portable`, `v138`) để bản này đọc cấu hình policy ở một nhánh registry riêng, không dùng chung với bản cài đặt gốc hay các bản portable khác. Để trống thì dùng chung nhánh mặc định. |

Dùng extension cài ngoài (`extensions_dir`)

1. Tắt trình duyệt (nếu đang mở).
2. Chép nguyên thư mục giải nén của extension vào thư mục `Extensions` (đã có sẵn từ lần chạy đầu, cạnh `Data`/`Cache`).
3. Mở lại trình duyệt, extension tự được tải, không cần làm gì thêm.