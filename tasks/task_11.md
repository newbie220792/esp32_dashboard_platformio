# task_11.md — Màn Calendar (mở bằng cách chạm vào đồng hồ), đồng bộ lịch Google qua Pi 5

Board: Guition JC4827W543C (480x272, LVGL 9.x, PlatformIO + Arduino). Làm tiếp sau `task_10.md`, giữ kiến trúc phân tầng ở `task_7.md`. Thiết kế nằm trên canvas, màn **12 · Calendar**.

## 1. Mục tiêu
- **Chạm vào giờ ở góc trên phải** của thanh trạng thái để mở màn Calendar. Màn này hiển thị lịch tháng và các sự kiện của hôm nay.
- Dữ liệu lấy từ **Google Calendar**, nhưng **Pi 5 là bên đồng bộ**. ESP32 chỉ gọi REST tới Pi 5 như Alerts. ESP32 **không** đăng nhập Google, không giữ khóa hay token của Google.
- **Chỉ đọc.** Không tạo, sửa hay xóa sự kiện từ ESP32.
- Không thêm tab mới. Màn Calendar là **màn phủ**, giống Settings và Alerts.

## 2. Lối vào
- Nhãn giờ trên thanh trạng thái của tab **Pi 5, Weather, Switches** (tab Claude usage nếu có thanh trạng thái tương tự) và trên thanh điều khiển của **tab Photos** (màn 11 trong `task_10.md`) đều chạm được.
- Nhãn giờ nhỏ, nên **mở rộng vùng chạm lên khoảng 48x36px** (ví dụ `lv_obj_set_ext_click_area`) để dễ bấm bằng ngón tay mà không đổi cách hiển thị.
- Chạm vào giờ thì mở màn Calendar bằng `lv_screen_load_anim` (trượt sang trái, khoảng 200 ms). Lưu chỉ số tab hiện tại. Nút `‹ Back` **quay về đúng tab đã rời đi** (bản canvas tĩnh chỉ trỏ về tab Pi 5).
- Mở từ tab Photos thì tạm dừng tải ảnh (theo quy tắc rời tab ở `task_10.md`), Back thì tiếp tục.
- Màn Calendar không nằm trong dải vuốt ngang.

## 3. Giao diện (màn 12)

### 3.1 Bố cục
- Thanh trên cao 36px: nút `‹ Back` (cao 32px, nền `#151B23`, bo 10) và nhãn `Calendar`.
- Dưới là **hai thẻ cạnh nhau**, khoảng cách 8px, nền `#151B23`, bo 12:
  - **Thẻ trái (lịch tháng)**: rộng 252px, padding 8px dọc và 10px ngang.
  - **Thẻ phải (sự kiện hôm nay)**: phần còn lại, padding 8px dọc và 12px ngang.

### 3.2 Thẻ trái: lịch tháng
- Hàng tiêu đề cao 28px: nút `‹` (đổi sang tháng trước), nhãn `November 2026` (font 14 đậm, tên tháng bằng tiếng Anh, ASCII), nút `›` (tháng sau). Mỗi nút cao 28px, rộng 32px, nền `#2A3646`, bo 8. **Mở rộng vùng chạm lên khoảng 44px** như ở mục 2.
- Hàng thứ trong tuần cao 16px: `Mo Tu We Th Fr Sa Su`, font 12, màu `#8B98A8`. Chủ nhật màu `#FF6B6B`. **Tuần bắt đầu từ thứ Hai.**
- Lưới ngày: **6 hàng cố định**, mỗi hàng cao 24px, 7 cột bằng nhau (khoảng 33px). Luôn vẽ 6 hàng để chiều cao không đổi giữa các tháng.
- Quy tắc ô ngày (font 12 đậm):
  - Ngày trong tháng: `#E6EDF3`; Chủ nhật: `#FF6B6B`.
  - Ngày của tháng trước hoặc tháng sau (lấp chỗ trống): `#3A4656`.
  - **Hôm nay:** nền `#3DD6C6`, bo 8, chữ `#0B0F14`, chấm nhỏ cùng màu chữ ở dưới số.
  - **Ngày có sự kiện:** chấm tròn 4px màu `#F5A524` ở đáy ô.
- Lưới ngày **chỉ để xem**. Ô ngày nhỏ (khoảng 33x24px) nên **không chạm chọn ngày**. Chỉ hai nút đổi tháng chạm được.
- Chỉ cho phép đổi trong khoảng **6 tháng trước đến 6 tháng sau** tháng hiện tại; ngoài khoảng đó vô hiệu hóa nút (nền tối, không phản hồi). Mỗi lần mở màn luôn bắt đầu ở **tháng hiện tại**.

### 3.3 Thẻ phải: sự kiện hôm nay
- Hàng tiêu đề cao 22px: bên trái `TODAY` (font 12 đậm, chữ hoa, `#3DD6C6`), bên phải ngày (ví dụ `Sun 29 Nov`, font 12, `#8B98A8`).
- Mỗi sự kiện **cao 40px**: thanh màu rộng 3px bên trái, dòng trên là giờ (font 12, `#8B98A8`, dạng `09:00 - 09:30` hoặc `11:30`), dòng dưới là tiêu đề (font 14 đậm, cắt bằng `…` nếu dài).
- Hiển thị **tối đa 4 dòng**. Nếu hôm nay có **nhiều hơn 4** sự kiện thì hiển thị 3 sự kiện đầu và dòng thứ 4 là `+N more` (`#8B98A8`, font 12), trong đó `N = tổng - 3`.
- Sự kiện cả ngày: dòng trên ghi `All day`, và xếp **trước** các sự kiện có giờ.
- Hôm nay không có sự kiện: biểu tượng lịch xám `#6B7788` và dòng `No events today` ở giữa thẻ.
- Màu thanh bên trái lấy theo thứ tự xoay vòng `#3DD6C6`, `#F5A524`, `#9AA8FF`, `#3DDC84`, không phụ thuộc màu lịch của Google (giữ giao diện thống nhất và tránh phải truyền mã màu).
- Chữ chỉ dùng **ASCII** (đã chốt ở `task_8.md`). Pi 5 bỏ dấu tiêu đề trước khi trả về (mục 5.3).

### 3.4 Trạng thái đặc biệt (cần dựng thêm, chưa có trên canvas)
- **Đang tải:** vòng xoay nhỏ ở thẻ phải, thẻ trái vẫn hiển thị lưới (không chấm sự kiện) vì lưới tính được cục bộ.
- **Lỗi hoặc mất Pi 5:** giữ dữ liệu lần trước (nếu có), thêm chip nhỏ `Offline` (chấm đỏ) ở góc trên phải thẻ phải. Chưa từng có dữ liệu thì thẻ phải hiển thị `Cannot load`.
- **Chưa đồng bộ giờ (NTP):** không đánh dấu "hôm nay" vì không biết ngày; thẻ phải hiển thị `Time not synced`.

## 4. API của Pi 5 (REST, Bearer token như `task_8.md`)

| Method | Đường dẫn | Mục đích |
|---|---|---|
| GET | `/api/calendar?month=YYYY-MM` | Ngày có sự kiện trong tháng và sự kiện của hôm nay. |

Ví dụ phản hồi:
```json
{
  "today": "2026-11-29",
  "month": "2026-11",
  "marked": [3, 10, 12, 19, 24, 29],
  "total": 4,
  "events": [
    {"start": "09:00", "end": "09:30", "title": "Team standup", "all_day": false},
    {"start": "11:30", "end": "", "title": "Dentist", "all_day": false}
  ],
  "synced_at": 1764380400
}
```
- `today`: ngày hôm nay theo múi giờ `Asia/Saigon`, do Pi 5 tính. ESP32 dùng thêm giờ NTP của chính nó để tự tô ô hôm nay, và dùng `today` để kiểm tra khớp.
- `marked`: các ngày (số từ 1 đến 31) của tháng `month` có ít nhất một sự kiện. **Sự kiện nhiều ngày** được đánh dấu ở mọi ngày nó trải qua.
- `events`: sự kiện **của hôm nay**, **tối đa 4 mục**, sắp xếp: cả ngày trước, rồi theo giờ bắt đầu. `total` là tổng số sự kiện hôm nay (có thể lớn hơn 4).
- `title`: chỉ ASCII, tối đa 40 ký tự.
- `synced_at`: thời điểm Pi 5 đồng bộ với Google lần gần nhất (UTC, giây). Có thể dùng để hiện cảnh báo nếu dữ liệu quá cũ (xem 5.4).
- Tham số `month` ngoài khoảng ±6 tháng thì trả `400`. Không có `month` thì dùng tháng hiện tại.
- Dung lượng phản hồi nhỏ (dưới 2 KB), không cần phân trang.

## 5. Phía Pi 5: đồng bộ với Google

### 5.1 Hai cách lấy lịch (chọn một trong cấu hình)
Viết lớp "nguồn lịch" có thể thay thế (provider), ESP32 không biết nguồn là gì:
- **A. Địa chỉ ICS bí mật** (khuyên thử trước, đơn giản): trong Google Calendar lấy "Secret address in iCal format" của từng lịch, Pi 5 tải file ICS định kỳ. Chỉ đọc, không cần Google Cloud. Phải tự bung các sự kiện lặp (dùng thư viện ICS có hỗ trợ sự kiện lặp, ví dụ `icalendar` kết hợp `recurring-ical-events`).
- **B. Google Calendar API (OAuth):** tạo dự án Google Cloud, bật Calendar API, quyền `calendar.readonly`, đăng nhập một lần để Pi 5 giữ refresh token. Gọi `events.list` với `singleEvents=true` và `orderBy=startTime` để Google bung sẵn sự kiện lặp.
- Cấu hình ở Pi 5 chọn `provider: ics` hoặc `provider: google_api`, và danh sách lịch cần hiển thị (một hoặc nhiều lịch gộp chung).

### 5.2 Lịch đồng bộ
- Pi 5 đồng bộ **mỗi 10 phút** (cấu hình được), lưu kết quả vào bộ nhớ đệm (SQLite hoặc JSON). `GET /api/calendar` **chỉ đọc từ bộ nhớ đệm**, không gọi Google theo từng yêu cầu, nên ESP32 nhận phản hồi nhanh và không phụ thuộc vào Google.
- Phạm vi lấy: từ 6 tháng trước đến 6 tháng sau tháng hiện tại (khớp giới hạn đổi tháng ở ESP32).
- Khi Google hoặc mạng lỗi: giữ bộ nhớ đệm cũ, ghi log, thử lại sau với khoảng chờ tăng dần; `synced_at` giữ nguyên giá trị cũ.

### 5.3 Chuẩn hóa dữ liệu
- Quy đổi tất cả giờ về múi giờ **`Asia/Saigon`** trước khi tính ngày và giờ.
- Bỏ sự kiện đã hủy (`cancelled`). Với sự kiện bạn đã từ chối tham dự: bỏ qua (cấu hình được).
- **Sự kiện cả ngày** đặt `all_day: true`. Sự kiện kết thúc đúng 00:00 của ngày sau không tính sang ngày sau.
- **Tiêu đề:** bỏ dấu tiếng Việt về ASCII (ví dụ thư viện `unidecode`), cắt còn 40 ký tự, thay ký tự xuống dòng và ký tự điều khiển bằng dấu cách.
- **Sự kiện riêng tư:** nếu sự kiện đặt chế độ riêng tư (hoặc cấu hình `hide_titles: true`), thay tiêu đề bằng `Busy`. Màn hình đặt ở nơi nhiều người thấy nên cần cân nhắc (xem mục 9).

### 5.4 Bảo mật
- **Địa chỉ ICS bí mật và refresh token chỉ nằm trên Pi 5**, trong file cấu hình có quyền `600`, **không đưa vào git** và **không đưa vào `secrets.h`** của ESP32.
- ESP32 chỉ có Bearer token để gọi Pi 5 (HTTP trong mạng nhà, như `task_8.md`).
- Với cách A, nếu địa chỉ ICS bị lộ thì vào Google Calendar tạo lại địa chỉ bí mật mới.
- Với cách B, nếu dự án Google Cloud ở trạng thái "Testing" thì refresh token có thể hết hạn sau khoảng 7 ngày. Kiểm tra chính sách hiện hành của Google và chuyển sang chế độ dùng ổn định trước khi dùng lâu dài. Cách A không gặp vấn đề này.
- Nếu `synced_at` cũ hơn 1 giờ, ESP32 có thể hiện chấm vàng nhỏ cạnh `TODAY` để báo dữ liệu có thể đã cũ (tùy chọn).

## 6. Phía ESP32

### 6.1 Tính lịch cục bộ
- Cấu hình múi giờ Việt Nam (`UTC+7`, không có giờ mùa hè) cho thời gian cục bộ, đồng bộ qua NTP.
- Tính thứ của ngày 1 và số ngày trong tháng cục bộ (không cần Pi 5 gửi). Sắp xếp lưới theo tuần bắt đầu từ thứ Hai, vẽ đủ 6 hàng (lấp bằng ngày tháng trước và tháng sau).
- Chuỗi tháng và thứ dùng bảng tên tiếng Anh viết tắt cố định (ASCII), lưu trong flash.

### 6.2 Tải dữ liệu
- Khi mở màn: gọi `GET /api/calendar?month=<tháng hiện tại>`. Khi bấm `‹` hoặc `›`: gọi lại với tháng mới. Hiển thị lưới ngay bằng dữ liệu tính cục bộ, các chấm sự kiện xuất hiện sau khi dữ liệu về.
- Khi màn đang mở: làm mới tháng đang xem mỗi **5 phút**. Màn đóng thì **không gọi gì**.
- Không gọi chồng: chỉ 1 yêu cầu chạy tại một thời điểm, yêu cầu mới hủy yêu cầu cũ nếu người dùng đổi tháng nhanh.
- Chỉ gọi khi Wi-Fi đã có IP. Timeout 5 giây.
- Dịch vụ `calendar_service` chạy trong task HTTP riêng (stack khoảng 8 KB), **không gọi từ task LVGL**. Dùng chung hàng đợi yêu cầu HTTP với Alerts và Photos nếu có.

### 6.3 Bộ nhớ
- Cấu trúc cố định, không cấp phát động:
  - `uint32_t marked_mask` (mỗi bit là một ngày trong tháng).
  - Mảng 4 sự kiện, mỗi sự kiện: `char start[6]`, `char end[6]`, `char title[41]`, cờ `all_day`.
  - `char month[8]`, `uint16_t total`, `uint32_t synced_at`.
- Phân tích JSON bằng ArduinoJson có bộ lọc (chỉ lấy trường cần), bộ đệm khoảng 2 KB.
- Màn Calendar tạo khi mở, **hủy khi rời** (`auto_del`), khoảng 80 đối tượng (lưới ngày 42 ô và nhãn). Đo `lv_mem_monitor` trước và sau khi mở rồi rời màn nhiều lần để chắc chắn không rò rỉ.

### 6.4 Quy tắc hiển thị
- Chỉ ASCII; lọc ký tự ngoài ASCII thành `?` trước khi đưa vào nhãn.
- Giá trị chưa có hiển thị `--`, không hiển thị `0` gây hiểu nhầm.
- Mất Wi-Fi: lưới vẫn hiển thị, thẻ phải giữ dữ liệu cũ kèm chip `Offline`.

## 7. Phân tầng (theo `task_7.md`)
- `services/calendar_service.*`: gọi REST, lưu `CalendarState` (cấu trúc ở 6.3), phát sự kiện khi có dữ liệu mới. **Không gọi LVGL.**
- `services/time_service.*` (hoặc phần sẵn có): cấu hình múi giờ, cờ đã đồng bộ NTP, hàm tính thứ và số ngày trong tháng.
- `ui/screen_calendar.*`: dựng màn, hai nút đổi tháng, 42 ô ngày, danh sách sự kiện; `lv_timer` làm mới. Chỉ tầng `ui/` gọi LVGL.
- `ui/status_bar.*`: gắn sự kiện chạm vào nhãn giờ, mở màn Calendar và lưu tab hiện tại.
- `app/`: đăng ký màn Calendar vào bộ điều hướng màn phủ.
- Pi 5 (mã riêng): `calendar_provider` (ics / google_api), `calendar_sync`, endpoint `/api/calendar`, cấu hình.

## 8. Các bước thực hiện
1. Pi 5: chọn nguồn lịch (A hoặc B), viết bộ đồng bộ và bộ nhớ đệm, chuẩn hóa dữ liệu (mục 5.3). Kiểm tra kết quả bằng `curl` với vài trường hợp: sự kiện cả ngày, nhiều ngày, lặp lại hàng tuần, sự kiện hủy, tiêu đề có dấu.
2. Pi 5: viết `GET /api/calendar?month=` đọc từ bộ nhớ đệm, kèm Bearer token.
3. ESP32: viết `time_service` (múi giờ, tính lịch tháng) và kiểm tra lưới với nhiều tháng khác nhau (tháng 2 năm nhuận, tháng bắt đầu vào Chủ nhật, tháng cần 6 hàng).
4. ESP32: dựng `screen_calendar` đúng kích thước và màu, dùng dữ liệu giả trước.
5. Viết `calendar_service` và nối với màn; thêm đổi tháng, giới hạn ±6 tháng.
6. Gắn lối vào: chạm nhãn giờ ở các tab, mở rộng vùng chạm, Back về đúng tab.
7. Thêm các trạng thái: đang tải, offline, không có sự kiện, chưa đồng bộ giờ.
8. Thử mất Wi-Fi, Pi 5 tắt, Google lỗi, nhiều hơn 4 sự kiện, tiêu đề dài.
9. Đo bộ nhớ như mục 6.3.
10. Cập nhật `CLAUDE.md` và `docs/` (API lịch, cách cấu hình nguồn lịch, bảo mật).

## 9. Tiêu chí hoàn thành
- Chạm vào giờ ở các tab Pi 5, Weather, Switches và Photos mở màn Calendar; Back quay về đúng tab.
- Lưới đúng với mọi tháng (kể cả tháng 2 năm nhuận), tuần bắt đầu từ thứ Hai, hôm nay được tô đúng.
- Ngày có sự kiện có chấm vàng, khớp với Google Calendar; sự kiện nhiều ngày chấm ở mọi ngày.
- Sự kiện hôm nay hiển thị đúng thứ tự (cả ngày trước), tối đa 4 dòng, có `+N more` khi nhiều hơn 4.
- Thêm hoặc sửa sự kiện trên Google thì sau tối đa khoảng 10–15 phút (chu kỳ Pi 5 cộng chu kỳ làm mới) màn Calendar cập nhật.
- Pi 5 hoặc Google lỗi: màn không treo, giữ dữ liệu cũ và báo `Offline`.
- Khóa và địa chỉ bí mật của Google không xuất hiện trong firmware, `secrets.h` hay git.
- Mở rồi rời màn nhiều lần không làm tụt heap hay bộ nhớ LVGL.
- `pio run` build thành công, không warning mới.
- sau khi run tes thành công thì tiến hành flash code cho esp32
- sau nạp firmware thành công thì commit và push code lên github với new branch và tạo MR vào develop

## 10. Cần xác nhận
- **Cách A (ICS) hay B (OAuth)?** Task viết theo hướng có thể thay nguồn; mặc định thử A trước.
- **Một hay nhiều lịch** cần hiển thị? Có cần gộp lịch được chia sẻ (gia đình, công việc) không?
- **Tuần bắt đầu từ thứ Hai** (mặc định trong thiết kế) hay Chủ nhật?
- **Riêng tư:** màn hình đặt nơi người khác nhìn thấy được. Có muốn ẩn tiêu đề sự kiện riêng tư thành `Busy`, hoặc ẩn tiêu đề mọi sự kiện, không?
- **Sự kiện đã từ chối tham dự** có hiển thị không? (mặc định: ẩn)