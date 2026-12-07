# Chrome++ Next Mini

Bản portable tối giản, dựa trên logic có sẵn từ [Chrome++ Next](https://github.com/Bush2021/chrome_plus). Chỉ giữ tính năng Portable, bỏ phần lớn tính năng nâng cao của bản gốc.

## Cài đặt

Tải gói `edge_portable-*.zip` tại trang [Releases](https://github.com/bibicadotnet/chrome-next-mini/releases/latest) và giải nén, sau đó làm theo hướng dẫn tương ứng với trình duyệt của bạn:

* **Với Chrome / Chromium / Brave / Helium / Vivaldi / Cốc Cốc / Catsxp / Yandex:**
  - Chép `chrome++.ini` và `version.dll` vào cùng thư mục chứa file chạy chính (`.exe`) của trình duyệt đó (`chrome.exe`, `brave.exe`, `browser.exe`... tùy trình duyệt).

* **Với Edge:**
  - Chép `chrome++.ini`, `setdll-x64.exe` và `version.dll` vào cùng thư mục với `msedge.exe`.
  - Mở PowerShell tại thư mục này và chạy lệnh:
     ```powershell
     .\setdll-x64.exe /d:version.dll msedge.exe
     ```

## Cảnh báo

- Phương pháp patch để chạy ở chế độ di động, Microsoft Defender Antivirus đôi khi có thể nhận diện nhầm nó là một phần mềm độc hại (thường sau 3-7 ngày, khi Microsoft cập nhập dữ liệu, sẽ hết cảnh báo)
- Các nội dung video, âm thanh có áp dụng kiểm tra bản quyền DRM như Netfix, Spotify sẽ không chạy được.

## Cấu hình chrome++.ini mặc định

Các tuỳ chọn đơn giản nhất có thể

```ini
[general]
data_dir=%app%\..\Data
cache_dir=%app%\..\Cache
extensions_dir=%app%\..\Extensions
command_line=
policy_key=Portable
```

## Cách cấu hình

| Tùy chọn | Chức năng |
| --- | --- |
| `data_dir`, `cache_dir` | Thư mục lưu dữ liệu và cache |
| `extensions_dir` | Thư mục chứa các extension cài ngoài (tải thủ công, không qua Store) muốn mang theo khi đổi máy. [Hướng dẫn chi tiết bên dưới](#dùng-extension-cài-ngoài-extensions_dir). |
| `command_line` | Thêm tham số khởi chạy cho trình duyệt, cách nhau bằng dấu cách, ví dụ `--lang=vi --no-first-run`. |
| `policy_key` | Đặt tên riêng (ví dụ `Portable`, `v138`) để bản này đọc cấu hình policy ở một nhánh registry riêng, không dùng chung với bản cài đặt gốc hay các bản portable khác. Để trống thì dùng chung nhánh mặc định. [Hướng dẫn chi tiết bên dưới](#cấu-hình-policy-riêng-policy_key). |

---

### Dùng extension cài ngoài (`extensions_dir`)

1. Tắt trình duyệt (nếu đang mở).
2. Chép nguyên thư mục giải nén của extension vào thư mục `Extensions` (đã có sẵn từ lần chạy đầu, cạnh `Data`/`Cache`).
3. Mở lại trình duyệt, extension tự được tải, không cần làm gì thêm.

---

### Cấu hình Policy riêng (`policy_key`)

Mặc định `policy_key=Portable` được bật sẵn để bản portable đọc cấu hình từ một nhánh registry tách biệt, tránh xung đột với bản cài đặt gốc trên máy.

1. Đặt tên định danh trong `chrome++.ini` (mặc định là `policy_key=Portable`).

2. Tạo một file văn bản đuôi `.reg` (ví dụ `policy.reg`) với nội dung mẫu bên dưới (đổi `Microsoft\Edge_Portable` thành trình duyệt bạn dùng: `Google\Chrome_Portable`, `Chromium_Portable`, `BraveSoftware\Brave_Portable`, `CocCoc_Portable`...):

```reg
Windows Registry Editor Version 5.00

; Phục hồi về mặc định
[-HKEY_CURRENT_USER\SOFTWARE\Policies\Microsoft\Edge_Portable]

; Cấu hình cài đặt
[HKEY_CURRENT_USER\SOFTWARE\Policies\Microsoft\Edge_Portable]

; Không dùng AI
"GeminiSettings"=dword:00000001
"GenAILocalFoundationalModelSettings"=dword:00000001
"AutofillPredictionSettings"=dword:00000002
"HelpMeWriteSettings"=dword:00000002
"AIModeSettings"=dword:00000001
```
> **Lưu ý:** Tính năng `policy_key` chỉ hỗ trợ các trình duyệt trong danh sách dưới đây:
> * **Microsoft Edge:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\Microsoft\Edge_Portable]`
> * **Google Chrome:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\Google\Chrome_Portable]`
> * **Chromium:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\Chromium_Portable]`
> * **Brave:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\BraveSoftware\Brave_Portable]`
> * **Cốc Cốc:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\CocCoc_Portable]`
> * **Catsxp:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\CatsxpSoftware\Catsxp_Portable]`
> * **Helium:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\Helium_Portable]`
> * **Vivaldi:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\Vivaldi_Portable]`
> * **Yandex Browser:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\YandexBrowser_Portable]`
>
> *(Nếu đổi `policy_key` sang tên khác, thay hậu tố `_Portable` bằng `_<tên_mới>` tương ứng).*

3. Nhấp đúp vào file `.reg` vừa tạo để nạp vào Registry, sau đó khởi động lại trình duyệt (kiểm tra tại `edge://policy` hoặc `chrome://policy`). Nếu muốn dùng chung Policy mặc định của hệ thống, chỉ cần để trống `policy_key=`.
