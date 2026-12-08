from __future__ import annotations

import argparse
import asyncio
import sys
import threading
import webbrowser
from typing import Any

from google import genai
from google.genai import types
from websockets.exceptions import WebSocketException

from .ai_config import (
    DEFAULT_GEMINI_PROVIDER,
    CredentialStoreError,
    get_api_key,
    store_api_key,
)

MODEL_ID = "gemini-robotics-er-2-streaming-preview"


def test_live_connection(api_key: str, timeout: float = 20.0) -> bool:
    value = api_key.strip()
    if not value or len(value) > 4096:
        raise CredentialStoreError(
            "Enter a non-empty API key no longer than 4096 characters."
        )
    async def connect(client: Any) -> bool:
        try:
            async with asyncio.timeout(timeout):
                async with client.aio.live.connect(
                    model=MODEL_ID,
                    config=types.LiveConnectConfig(response_modalities=["TEXT"]),
                ) as session:
                    await session.send_client_content(
                        turns=types.Content(
                            role="user",
                            parts=[types.Part(
                                text=(
                                    "This is an Asteroid setup connectivity check. "
                                    "Reply with a brief confirmation."
                                )
                            )],
                        ),
                        turn_complete=True,
                    )
                    response_text: list[str] = []
                    turn_complete = False
                    async for message in session.receive():
                        server_content = message.server_content
                        if server_content and server_content.model_turn:
                            response_text.extend(
                                part.text
                                for part in server_content.model_turn.parts or []
                                if part.text
                            )
                        if server_content and server_content.turn_complete:
                            turn_complete = True
                            break
                    if not turn_complete:
                        raise CredentialStoreError(
                            "Gemini Live ended before completing the setup check."
                        )
                    return bool(response_text)
        finally:
            await client.aio.aclose()

    try:
        client = genai.Client(
            api_key=value,
            http_options=types.HttpOptions(api_version="v1beta"),
        )
        return asyncio.run(connect(client))
    except TimeoutError as error:
        raise CredentialStoreError(
            f"Gemini Live connection check timed out after {timeout:g} seconds."
        ) from error
    except genai.errors.APIError as error:
        details = _safe_diagnostic(error, value)
        if error.code in (401, 403):
            details += " Check that the key is valid and can access this preview model."
        elif error.code == 429:
            details += " Check the Google AI Studio project quota and billing settings."
        raise CredentialStoreError(
            f"Gemini Live connection check failed: {details}"
        ) from error
    except (OSError, ValueError, WebSocketException) as error:
        raise CredentialStoreError(
            "Gemini Live connection check failed: " + _safe_diagnostic(error, value)
        ) from error


def _safe_diagnostic(error: Exception, api_key: str) -> str:
    detail = str(error).replace(api_key, "[redacted]") if api_key else str(error)
    detail = " ".join(detail.split())
    return f"{type(error).__name__}: {detail[:400]}" if detail else type(error).__name__


def _key_for_test(provider_id: str, entered_key: str) -> str:
    value = entered_key.strip()
    if value:
        return value
    saved_key = get_api_key(provider_id)
    if not saved_key:
        raise CredentialStoreError(
            "Enter an API key, or save one before testing the connection."
        )
    return saved_key


def run_setup_gui(provider_id: str = DEFAULT_GEMINI_PROVIDER) -> bool:
    try:
        import tkinter as tk
        from tkinter import messagebox
    except ImportError as error:
        raise CredentialStoreError(
            "The desktop setup window requires Python Tk support."
        ) from error

    try:
        root = tk.Tk()
    except tk.TclError as error:
        raise CredentialStoreError(
            "Could not open the setup window. Run it in a desktop session."
        ) from error

    try:
        saved_key = get_api_key(provider_id)
    except CredentialStoreError as error:
        credential_status = f"Credential manager unavailable: {error}"
    else:
        credential_status = (
            "A key is saved. Enter a replacement or test the saved key."
            if saved_key
            else "Key is not saved."
        )

    root.title("Asteroid Setup")
    root.resizable(False, False)
    root.columnconfigure(0, weight=1)
    tk.Label(
        root,
        text="Asteroid AI setup",
        font=("TkDefaultFont", 15, "bold"),
    ).grid(row=0, column=0, padx=24, pady=(20, 6), sticky="w")
    tk.Label(
        root,
        text=(
            "Connect Gemini Robotics ER 2 Streaming Preview. The key stays on "
            "this computer in its operating-system credential manager. This "
            "configures cloud access only; it does not configure or enable a robot."
        ),
        justify="left",
        wraplength=460,
    ).grid(row=1, column=0, padx=24, pady=(0, 16), sticky="w")

    details = tk.LabelFrame(root, text="Cloud model")
    details.grid(row=2, column=0, padx=24, pady=(0, 14), sticky="ew")
    tk.Label(details, text="Provider").grid(
        row=0, column=0, padx=(12, 8), pady=(10, 4), sticky="w"
    )
    tk.Label(details, text="Google Gemini Robotics ER 2").grid(
        row=0, column=1, padx=8, pady=(10, 4), sticky="w"
    )
    tk.Label(details, text="Connection").grid(
        row=1, column=0, padx=(12, 8), pady=(4, 10), sticky="w"
    )
    tk.Label(details, text="Live streaming API (WebSocket)").grid(
        row=1, column=1, padx=8, pady=(4, 10), sticky="w"
    )

    tk.Label(root, text="Google AI API key").grid(
        row=3, column=0, padx=24, pady=(0, 4), sticky="w"
    )
    key_entry = tk.Entry(root, show="*", width=58)
    key_entry.grid(row=4, column=0, padx=24, pady=(0, 6), sticky="ew")
    tk.Button(
        root,
        text="Open Google AI Studio to create an API key",
        command=lambda: webbrowser.open("https://aistudio.google.com/app/apikey"),
    ).grid(row=5, column=0, padx=24, pady=(0, 6), sticky="w")
    tk.Label(
        root,
        text="Do not paste a key shared in chat; rotate it first.",
        justify="left",
        wraplength=460,
    ).grid(row=6, column=0, padx=24, pady=(0, 12), sticky="w")
    status_text = tk.StringVar(value=credential_status)
    diagnostic: str | None = None
    tk.Label(
        root,
        textvariable=status_text,
        anchor="w",
        justify="left",
        wraplength=460,
    ).grid(row=7, column=0, padx=24, pady=(0, 10), sticky="ew")

    buttons = tk.Frame(root)
    buttons.grid(row=8, column=0, padx=24, pady=(0, 20), sticky="e")
    test_button = tk.Button(buttons, text="Test Live connection")
    copy_error_button = tk.Button(buttons, text="Copy error details", state="disabled")
    save_button = tk.Button(buttons, text="Save key securely")
    close_button = tk.Button(buttons, text="Close", command=root.destroy)
    close_button.pack(
        side="right", padx=(8, 0)
    )
    save_button.pack(side="right", padx=(8, 0))
    test_button.pack(side="right")
    copy_error_button.pack(side="left")

    def save_key() -> None:
        nonlocal diagnostic
        try:
            store_api_key(provider_id, key_entry.get())
        except CredentialStoreError as error:
            status_text.set(f"Could not save API key: {error}")
            diagnostic = str(error)
            copy_error_button.configure(state="normal")
            return
        key_entry.delete(0, tk.END)
        diagnostic = None
        copy_error_button.configure(state="disabled")
        status_text.set("API key saved in the operating-system credential manager.")
        messagebox.showinfo(
            "Asteroid setup",
            "The API key is stored securely on this computer.",
            parent=root,
        )

    def finish_test(
        error: CredentialStoreError | None,
        received_text: bool | None,
    ) -> None:
        nonlocal diagnostic
        test_button.configure(state="normal")
        save_button.configure(state="normal")
        close_button.configure(state="normal")
        if error is not None:
            status_text.set(f"Connection check failed: {error}")
            diagnostic = str(error)
            copy_error_button.configure(state="normal")
            return
        diagnostic = None
        copy_error_button.configure(state="disabled")
        if received_text:
            status_text.set(
                "Gemini Live connected and returned text. You can save the key securely."
            )
        else:
            status_text.set(
                "Gemini Live completed the check but returned no text. Connectivity "
                "is confirmed; usable text output is not. You can still save the key."
            )

    def copy_error() -> None:
        if diagnostic is None:
            return
        try:
            root.clipboard_clear()
            root.clipboard_append(diagnostic)
            root.update()
        except tk.TclError:
            detail_window = tk.Toplevel(root)
            detail_window.title("Gemini connection diagnostic")
            text = tk.Text(detail_window, width=76, height=8, wrap="word")
            text.pack(padx=12, pady=12, fill="both", expand=True)
            text.insert("1.0", diagnostic)
            text.focus_set()
            text.tag_add("sel", "1.0", "end")
            status_text.set(
                "Clipboard unavailable. Select the diagnostic text in the new window."
            )
            return
        status_text.set("Diagnostic copied. It does not contain the API key.")

    def test_key() -> None:
        api_key = key_entry.get()
        status_text.set("Testing Gemini Live connection...")
        test_button.configure(state="disabled")
        save_button.configure(state="disabled")
        close_button.configure(state="disabled")

        def worker() -> None:
            try:
                received_text = test_live_connection(
                    _key_for_test(provider_id, api_key)
                )
            except CredentialStoreError as caught_error:
                root.after(0, finish_test, caught_error, None)
                return
            root.after(0, finish_test, None, received_text)

        threading.Thread(target=worker, daemon=True).start()

    test_button.configure(command=test_key)
    copy_error_button.configure(command=copy_error)
    save_button.configure(command=save_key)
    key_entry.focus_set()
    root.mainloop()
    return True


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="asteroid-setup",
        description="Configure the host-side Gemini Robotics ER 2 Streaming provider.",
    )
    parser.add_argument(
        "--provider-id",
        default=DEFAULT_GEMINI_PROVIDER,
        help="provider ID for secure credential storage",
    )
    args = parser.parse_args(argv)
    try:
        run_setup_gui(args.provider_id)
    except CredentialStoreError as error:
        print(f"asteroid-setup: {error}", file=sys.stderr)
        return 1
    return 0
