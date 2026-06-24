// Konfigurasi Global
const SHEET_NAME = "cabai_2";
const EMAIL_RECIPIENT = "pmacmonitoring@gmail.com";

function doGet(e) {
  // === Kalau ESP kirim data ===
  if (e && e.parameter && e.parameter.suhu) {
    return saveFromESP(e);
  }

  // === Kalau diminta JSON (untuk dashboard) ===
  if (e && e.parameter && e.parameter.mode === "json") {
    return ContentService
      .createTextOutput(JSON.stringify(getData()))
      .setMimeType(ContentService.MimeType.JSON);
  }

  // === Kalau buka dari browser ===
  return HtmlService
    .createHtmlOutputFromFile("index")
    .setXFrameOptionsMode(HtmlService.XFrameOptionsMode.ALLOWALL);
}

// ================= SIMPAN DATA DARI ESP =================
function saveFromESP(e) {
  // Menggunakan Script Lock untuk mencegah tabrakan data (race condition)
  // jika ada lebih dari 1 request masuk di detik yang sama
  const lock = LockService.getScriptLock();
  
  try {
    // Tunggu maksimal 5 detik untuk mendapat giliran menulis
    lock.waitLock(5000);
    
    const sheet = SpreadsheetApp.getActiveSpreadsheet().getSheetByName(SHEET_NAME);
    const p = e.parameter;
    
    const status = p.status || "Normal";
    const alertVal = Number(p.alert) || 0;
    const rq = p.rq || "0";
    const ethanol = p.ethanol || "0";
    const suhu = p.suhu || "0";
    const hum = p.hum || "0";
    const co2 = p.co2 || "0";
    const o2p = p.o2p || "0";
    const mistStatus = p.mist == "1" ? "ON" : "OFF";
    const timestamp = new Date();

    sheet.appendRow([
      timestamp,                               // 0 Timestamp
      Number(suhu) || 0,                       // 1
      Number(hum) || 0,                        // 2
      Number(ethanol) || 0,                    // 3
      Number(co2) || 0,                        // 4 CO2 PPM
      Number(p.o2ppm) || 0,                    // 5 O2 PPM
      Number(o2p) || 0,                        // 6 O2 %
      Number(p.co2p) || 0,                     // 7 CO2 %
      Number(rq) || 0,                         // 8 RQ
      mistStatus,                              // 9 Mist
      status,                                  // 10 Status
      alertVal                                 // 11 Alert
    ]);

    // EMAIL NOTIFICATION SYSTEM 
    handleEmailAlert(status, alertVal, timestamp, rq, ethanol, suhu, hum, co2, o2p, mistStatus, sheet);

    return ContentService
      .createTextOutput("OK")
      .setMimeType(ContentService.MimeType.TEXT);

  } catch (err) {
    return ContentService
      .createTextOutput("Error: " + err.message)
      .setMimeType(ContentService.MimeType.TEXT);
  } finally {
    // Selalu lepas lock apapun yang terjadi
    lock.releaseLock();
  }
}

// ================= FUNGSI KIRIM EMAIL =================
function handleEmailAlert(status, alertVal, timestamp, rq, ethanol, suhu, hum, co2, o2p, mistStatus, sheet) {
  try {
    const props = PropertiesService.getScriptProperties();
    const lastStatus = props.getProperty("LAST_STATUS") || "Normal";

    if (alertVal > 0) {
      // Jika status berubah atau memburuk
      if (status !== "Normal" && lastStatus !== status) {
        const subject = `🚨 Peringatan mPMAC: Status ${status} Terdeteksi!`;
        const message = `Sistem mPMAC mendeteksi kondisi peringatan.

Timestamp: ${timestamp.toLocaleString()}
Status Alert: ${status}
RQ: ${rq}
Ethanol: ${ethanol} ppm
-------------------------------------
Suhu: ${suhu} °C
RH: ${hum} %
CO2: ${co2} ppm
O2: ${o2p} %
Mist: ${mistStatus}

Harap segera periksa dashboard mPMAC Anda.`;
                      
        MailApp.sendEmail(EMAIL_RECIPIENT, subject, message);
      }
      props.setProperty("LAST_STATUS", status);
    } else {
      // Jika baru saja kembali ke Normal
      if (lastStatus !== "Normal") {
        const subject = "✅ Info mPMAC: Kondisi Kembali Normal";
        const message = `Kondisi sistem peringatan telah kembali normal pada ${timestamp.toLocaleString()}.\n\nRQ dan Ethanol sudah berada di bawah ambang batas bahaya.`;
        
        MailApp.sendEmail(EMAIL_RECIPIENT, subject, message);
      }
      props.setProperty("LAST_STATUS", "Normal");
    }
  } catch (err) {
    // Tulis pesan error ke sheet agar kita tahu apa penyebab gagalnya!
    sheet.appendRow([new Date(), "ERROR EMAIL: " + err.message, "", "", "", "", "", "", "", "", "", ""]);
  }
}

// ================= AMBIL DATA UNTUK DASHBOARD =================
function getData(){
  const sheet = SpreadsheetApp.getActiveSpreadsheet().getSheetByName(SHEET_NAME);
  return sheet.getDataRange().getValues();
}

// ================= FUNGSI TEST (JALANKAN UNTUK OTORISASI) =================
function testEmail() {
  try {
    console.log("Mencoba mengirim email ke: " + EMAIL_RECIPIENT);
    MailApp.sendEmail(EMAIL_RECIPIENT, "Test Email mPMAC", "Jika Anda menerima email ini, berarti otorisasi sukses dan fitur email berjalan normal.");
    console.log("SUKSES! Email berhasil dikirim ke server Google.");
  } catch(e) {
    console.log("ERROR GAGAL KIRIM: " + e.message);
  }
}
