# AppNetBlocker

Chặn mạng của một ứng dụng Windows và của các tiến trình mà nó khởi chạy.

[![Build](https://github.com/duykhanhxx03/AppNetBlocker/actions/workflows/build.yml/badge.svg)](https://github.com/duykhanhxx03/AppNetBlocker/actions/workflows/build.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

AppNetBlocker là tiện ích Windows chặn lưu lượng đi vào (Inbound), đi ra (Outbound) hoặc cả hai của ứng dụng bạn chọn.
Chương trình thêm filter qua Windows Filtering Platform (WFP) từ user mode nên không phải cài driver. Giao diện viết
bằng WinUI 3.

English: [README.en.md](README.en.md)

![Cửa sổ chính: danh sách ứng dụng bị chặn và thiết lập của ứng dụng đang chọn](docs/screenshots/main.png)

![Hộp chọn ứng dụng đang chạy, có ô tìm kiếm](docs/screenshots/picker.png)

## Tính năng

- Chọn ứng dụng từ danh sách chương trình đang chạy (chương trình có cửa sổ xếp trước, có ô tìm kiếm), hoặc duyệt tới
  một file `.exe` bất kỳ.
- Chặn kết nối đi ra, kết nối đi vào, hoặc cả hai.
- Exe do ứng dụng bị chặn khởi chạy cũng được phát hiện và chặn theo. Bạn chọn phạm vi: exe nằm trong thư mục ứng dụng
  (mặc định), mọi tiến trình con, hoặc không chặn tiến trình con. Có thể loại trừ riêng từng exe con.
- Kết nối nội bộ mặc định vẫn được phép, vì nhiều ứng dụng tự giao tiếp qua `127.0.0.1`. Có thể tắt cho từng luật.
- Luật có thể giữ hiệu lực khi AppNetBlocker đã tắt và sau khi khởi động lại máy.
- Đóng cửa sổ thì chương trình thu về khay hệ thống và tiếp tục theo dõi tiến trình con. Có thể cho chạy cùng Windows.
- `--cleanup` hoặc trình gỡ cài đặt xoá mọi filter mà chương trình đã thêm.

## Cách hoạt động

Với mỗi exe bị chặn, AppNetBlocker thêm filter `BLOCK` so khớp theo danh tính ứng dụng
(`FWPM_CONDITION_ALE_APP_ID`) tại các layer WFP sau:

| Hướng | Layer |
|-------|-------|
| Outbound | `FWPM_LAYER_ALE_AUTH_CONNECT_V4` / `_V6` |
| Inbound  | `FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4` / `_V6` |

Khi bật tuỳ chọn localhost, mỗi filter có thêm một điều kiện loại trừ lưu lượng loopback. Mọi filter thuộc cùng một
provider và một sublayer, nhờ đó chương trình tìm lại và gỡ được chúng về sau.

WFP ở user mode so khớp được theo đường dẫn exe nhưng không có điều kiện theo PID. Để xử lý tiến trình con,
AppNetBlocker theo dõi cây tiến trình rồi thêm filter cho các exe tìm thấy trong đó. Một phiên ETW trên
`Microsoft-Windows-Kernel-Process` báo mọi lần tạo tiến trình, kể cả tiến trình thoát sau vài mili giây. Mỗi 300 ms
chương trình còn quét danh sách tiến trình để bắt các tiến trình đã chạy sẵn, và cách này vẫn hoạt động nếu không mở
được phiên ETW.

Exe tìm được theo cách này được lưu cùng luật, nên lần chạy sau filter của nó đã có sẵn.

## Giới hạn

- Exe con chưa từng xuất hiện có thể kết nối trước khi filter của nó được tạo. Khi thử, `curl` chạy dưới dạng tiến
  trình con đã hoàn thành trọn một yêu cầu ở lần chạy đầu và bị chặn từ lần thứ hai. Muốn bịt khe hở này phải có driver
  WFP callout ở kernel mode.
- Luật áp dụng cho file, ở bất cứ đâu file đó chạy. Ở chế độ "mọi tiến trình con", một chương trình dùng chung mà ứng
  dụng gọi (trình duyệt, `cmd.exe`, `msedgewebview2.exe`) sẽ mất mạng trên toàn hệ thống cho tới khi bạn loại trừ nó
  trong danh sách exe con.
- Exe con mới chỉ được phát hiện khi AppNetBlocker đang chạy. Nằm ở khay cũng tính là đang chạy.
- Tên miền vẫn phân giải được. Dịch vụ DNS Client của Windows tra cứu thay ứng dụng, còn các kết nối sau đó mới bị chặn.
- Ứng dụng Store (UWP và MSIX) không nằm trong phạm vi, lưu lượng do dịch vụ hệ thống gửi thay ứng dụng cũng vậy.
- Chương trình chạy bằng quyền quản trị có thể xoá filter, nên đừng dùng công cụ này để cô lập phần mềm bạn không tin.
- `svchost.exe`, `lsass.exe` và vài exe hệ thống khác không bao giờ được tự động thêm làm exe con, vì chặn chúng sẽ
  cắt mạng của cả Windows.

## Yêu cầu

- Windows 11, x64. Tôi phát triển và thử trên Windows 11, chưa thử trên Windows 10.
- Quyền Administrator, vì WFP yêu cầu quyền này để thêm filter.
- [Windows App Runtime 1.7](https://learn.microsoft.com/windows/apps/windows-app-sdk/downloads). Nếu máy chưa có,
  chương trình sẽ đề nghị mở trang tải khi khởi động.

## Build

Cần Visual Studio 2022 với workload "Desktop development with C++", gồm MSVC, Windows SDK, CMake và Ninja. Không cần bộ
công cụ UWP và XAML.

```bat
build.bat
```

Kết quả nằm trong `build\`:

```
AppNetBlocker.exe
Microsoft.WindowsAppRuntime.Bootstrap.dll
```

Giữ file DLL cạnh file exe. Script chuyển các tham số thừa cho CMake. `build.bat -DANB_ASINVOKER=ON` tạo bản phát triển
không xin nâng quyền, trong đó giao diện chạy được còn việc chặn thì không.

Giao diện viết bằng C++/WinRT và không có bước biên dịch XAML. Markup nằm trong [`src/main.cpp`](src/main.cpp) và được
phân tích lúc chạy bằng `XamlReader`. CMake sinh header C++/WinRT lúc cấu hình từ metadata trong
[`third_party/windowsappsdk`](third_party/windowsappsdk), dùng `cppwinrt.exe` của Windows SDK. Chương trình không đóng
gói và phụ thuộc framework, DLL bootstrap tìm Windows App Runtime lúc khởi động.

## Cài đặt

Sau khi build, chạy:

```bat
install.bat
```

Script xin quyền Administrator, chép chương trình vào `%ProgramFiles%\AppNetBlocker`, tạo lối tắt trong Start Menu và
đăng ký một mục trong Settings > Apps > Installed apps.

Tuỳ chọn "chạy cùng Windows" tạo một scheduled task chạy với quyền cao. Người dùng thường không ghi được vào
`Program Files` nên không thể thay file exe mà task đó khởi chạy. Chạy chương trình từ thư mục build thì không có lớp
bảo vệ này.

Để gỡ, dùng Installed apps hoặc chạy `uninstall.ps1` trong thư mục cài đặt. Việc gỡ xoá toàn bộ filter, task khởi động,
lối tắt, cấu hình và file chương trình.

## Sử dụng

1. Mở AppNetBlocker, chọn "Chặn một ứng dụng" để chọn ứng dụng đang chạy, hoặc "Duyệt file .exe" để duyệt file.
2. Chọn một luật để đổi hướng chặn, tuỳ chọn localhost và cách xử lý tiến trình con.
3. Dùng công tắc ở mỗi dòng để tắt và bật lại luật mà không phải xoá.

Nút đóng cửa sổ thu chương trình về khay hệ thống. "Thoát", trong cửa sổ hoặc trong menu ở khay, mới tắt hẳn.

### Dòng lệnh

| Tham số | Tác dụng |
|---------|----------|
| `--tray` | Khởi động ẩn ở khay. |
| `--config <file>` | Dùng file cấu hình khác. Phiên bản khởi động kiểu này chạy song song với phiên bản thường. |
| `--cleanup` | Gỡ mọi filter, provider và sublayer WFP cùng task khởi động, rồi thoát. |
| `--quiet` | Dùng kèm `--cleanup` để không hiện hộp thông báo. |
| `--demo` | Chỉ hiện giao diện: luật trông như đang áp dụng nhưng không filter nào được tạo. Dùng để chụp màn hình và làm giao diện. |

Cấu hình lưu ở `%ProgramData%\AppNetBlocker\config.ini`.

## Cấu trúc dự án

```
src/
  main.cpp       Giao diện WinUI 3, biểu tượng khay, xử lý lệnh
  wfp.cpp        Windows Filtering Platform: provider, sublayer, filter
  tracker.cpp    Phát hiện tiến trình con (ETW và quét tiến trình)
  config.cpp     File cấu hình
  common.h       Mô hình dữ liệu và khai báo dùng chung
res/             Icon, mẫu manifest, tài nguyên phiên bản
installer/       Script cài đặt và gỡ cài đặt
test/            Script kiểm thử và chương trình phụ trợ
third_party/     Metadata, header và bootstrapper của Windows App SDK
```

## Kiểm thử

GitHub Actions build dự án ở mỗi lần push và pull request, rồi lưu file exe làm artifact. CI không chạy test, vì test cần quyền Administrator, mạng thật và thay đổi filter của tường lửa. Có hai script PowerShell để tự kiểm thử trên bản build thật. Cả hai phải chạy bằng quyền Administrator,
làm việc trên bản sao `curl.exe` và `cmd.exe` trong `%TEMP%`, và tự xoá những gì đã tạo.

| Script | Nội dung |
|--------|----------|
| `test\smoke-test.ps1` | Hướng chặn, exe con, luật bền vững và `--cleanup`, thiết lập qua file cấu hình. |
| `test\gui-test.ps1` | Thao tác trên các điều khiển bằng UI Automation và kiểm tra tác động lên kết nối thật. |

`gui-test.ps1` cần hai chương trình phụ trợ được build trước vào `%TEMP%\AppNetBlockerTest\bin`. Lệnh `cl` cho từng
chương trình ghi ở đầu [`test/listen.c`](test/listen.c) và [`test/quick.c`](test/quick.c).

Test dùng chung provider WFP với bản đã cài và xoá filter của nó, nên đừng chạy khi bạn đang có luật cần giữ.

## Đóng góp

Hoan nghênh issue và pull request. Những việc sẽ giúp nhiều nhất:

- driver callout ở kernel mode, để chặn theo tiến trình và bịt khe hở ở lần chạy đầu,
- giao diện tiếng Anh,
- ghi nhớ kích thước và vị trí cửa sổ,
- bộ cài đóng gói và bản phát hành có chữ ký.

Trong pull request, hãy nêu bạn đã kiểm thử thay đổi thế nào và phần nào chưa kiểm thử được.

## Thành phần bên thứ ba

[`third_party/windowsappsdk`](third_party/windowsappsdk) chứa file từ Microsoft Windows App SDK 1.7 và WebView2 SDK:
metadata, header, thư viện và DLL bootstrap. Chúng thuộc sở hữu của Microsoft và được cấp phép theo điều khoản trong
`LICENSE.txt` và `LICENSE-WebView2.txt` ở thư mục đó. Giấy phép MIT bên dưới không áp dụng cho chúng.

## Giấy phép

Mã nguồn của AppNetBlocker được phát hành theo [giấy phép MIT](LICENSE).
