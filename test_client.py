import base64
import os
import sys

import httpx

SERVER_URL = "http://127.0.0.1:8000/ask_ammar"
AUDIO_FILE_PATH = sys.argv[1] if len(sys.argv) > 1 else "my_voice.wav"
GAME_API_KEY = os.getenv("GAME_API_KEY", "")  # نفس القيمة الموجودة في .env

if not os.path.exists(AUDIO_FILE_PATH):
    sys.exit(f"لم أجد الملف الصوتي: {AUDIO_FILE_PATH}  (استعمل: python test_client.py ملفك.wav)")

headers = {"x-api-key": GAME_API_KEY} if GAME_API_KEY else {}
with open(AUDIO_FILE_PATH, "rb") as f:
    r = httpx.post(SERVER_URL, headers=headers, files={"file": (os.path.basename(AUDIO_FILE_PATH), f)}, timeout=90.0)

if r.status_code != 200:
    sys.exit(f"[خطأ {r.status_code}] {r.text}")

d = r.json()
print("سؤال اللاعب :", d["user_query"])
print("رد سي عمار  :", d["text"])
with open("ammar_response.wav", "wb") as out:
    out.write(base64.b64decode(d["audio_base64"]))
print("تم حفظ الرد الصوتي في ammar_response.wav")