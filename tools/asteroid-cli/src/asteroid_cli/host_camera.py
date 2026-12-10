from __future__ import annotations


class HostCameraError(RuntimeError):
    pass


class HostCameraAdapter:
    """Capture a still frame from the host webcam for Asteroid's camera bridge."""

    def capture_png(self) -> bytes:
        try:
            import cv2
        except (ImportError, OSError) as error:
            raise HostCameraError(
                "Asteroid webcam support is unavailable. Reinstall Asteroid and "
                "ensure the host camera runtime is installed."
            ) from error

        camera = None
        try:
            camera = cv2.VideoCapture(0)
            if not camera.isOpened():
                raise HostCameraError(
                    "Asteroid could not open the host webcam. Check camera connection "
                    "and permissions."
                )
            captured, image = camera.read()
        except HostCameraError:
            raise
        except cv2.error as error:
            raise HostCameraError(f"Host webcam capture failed: {error}") from error
        finally:
            if camera is not None:
                camera.release()

        if not captured or image is None:
            raise HostCameraError("Host webcam did not return an image.")
        try:
            encoded, png = cv2.imencode(".png", image)
        except cv2.error as error:
            raise HostCameraError(f"Could not encode the webcam frame: {error}") from error
        if not encoded:
            raise HostCameraError("Could not encode the webcam frame as PNG.")
        data = png.tobytes()
        if not data.startswith(b"\x89PNG\r\n\x1a\n") or len(data) > 4 * 1024 * 1024:
            raise HostCameraError("Host webcam returned an invalid or oversized PNG frame.")
        return data
