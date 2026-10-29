import os
from dotenv import load_dotenv
from google import genai

load_dotenv()
client = genai.Client(api_key=os.getenv("AQ.Ab8RN6Jr08Fmgtg3E5OiUv7vEdeSkyqjt5AQH76PtGbPeUXWaw"))
for m in client.models.list():
    if "generateContent" in (m.supported_actions or []):
        print(m.name)