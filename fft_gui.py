# =====================================
# RP2040 FFT Spectrum Analyzer GUI
# Receives 2048 FFT bins as 16.15 fixed-point
# values over UART and displays them
# as a live frequency spectrum.
# =====================================

import threading
import serial
import serial.tools.list_ports
import numpy as np
import tkinter as tk
from tkinter import ttk, messagebox

import matplotlib
matplotlib.use("TkAgg")

from matplotlib.backends.backend_tkagg import FigureCanvasTkAgg
import matplotlib.pyplot as plt

# =====================================
# Configuration
# =====================================
BAUD_RATE = 2_000_000

FFT_BINS = 1024
FFT_FRAME_BYTES = FFT_BINS * 4

SAMPLING_RATE = 10_000

max_display_mag = 1.0

# =====================================
# Globals
# =====================================
fft_data = np.zeros(FFT_BINS, dtype=np.float32)

fft_lock = threading.Lock()
stop_event = threading.Event()

serial_thread = None
ser = None
running = False

DISPLAY_BINS = FFT_BINS // 2

freq_axis = np.linspace(
    0,
    SAMPLING_RATE / 2,
    DISPLAY_BINS,
    endpoint=False
)
# =====================================
# Serial Reader Thread
# =====================================
def serial_reader(port):
    global ser

    try:
        ser = serial.Serial(
            port,
            BAUD_RATE,
            timeout=0.1
        )

    except Exception as e:
        root.after(
            0,
            lambda: messagebox.showerror(
                "Serial Error",
                str(e)
            )
        )
        return

    while not stop_event.is_set():

        try:

            frame = ser.read(FFT_FRAME_BYTES)

            if len(frame) != FFT_FRAME_BYTES:
                continue

            values = np.frombuffer(
                frame,
                dtype="<i4"
            )

            magnitudes = (
                values.astype(np.float32)
                / 32768.0
            )

            with fft_lock:
                fft_data[:] = magnitudes

        except serial.SerialException:
            break

        except Exception as e:
            print("Serial Error:", e)
            break

    if ser and ser.is_open:
        ser.close()

    print("Serial thread exited cleanly")


# =====================================
# GUI Setup
# =====================================
root = tk.Tk()

root.title("RP2040 FFT Spectrum Analyzer")
root.geometry("1000x700")

# =====================================
# Top Controls
# =====================================
control_frame = ttk.Frame(root)
control_frame.pack(
    fill="x",
    padx=10,
    pady=5
)

# -------------------------------------
# COM Port Selection
# -------------------------------------
port_var = tk.StringVar()

port_menu = ttk.Combobox(
    control_frame,
    textvariable=port_var,
    width=20
)

port_menu.pack(
    side="left",
    padx=5
)

def refresh_ports():

    ports = [
        p.device
        for p in serial.tools.list_ports.comports()
    ]

    port_menu["values"] = ports

    if ports:
        port_var.set(ports[0])

refresh_btn = ttk.Button(
    control_frame,
    text="Refresh Ports",
    command=refresh_ports
)

refresh_btn.pack(
    side="left",
    padx=5
)

# -------------------------------------
# Start / Stop Button
# -------------------------------------
start_btn = ttk.Button(
    control_frame,
    text="Start"
)

start_btn.pack(
    side="left",
    padx=5
)

# -------------------------------------
# Hold Peak Checkbox
# -------------------------------------
peak_hold_var = tk.BooleanVar(value=False)

peak_hold_checkbox = ttk.Checkbutton(
    control_frame,
    text="Peak Hold",
    variable=peak_hold_var
)

peak_hold_checkbox.pack(
    side="left",
    padx=10
)

# -------------------------------------
# Clear Spectrum Button
# -------------------------------------
def clear_spectrum():

    global fft_data

    with fft_lock:
        fft_data[:] = 0

clear_btn = ttk.Button(
    control_frame,
    text="Clear",
    command=clear_spectrum
)

clear_btn.pack(
    side="left",
    padx=5
)

# =====================================
# FFT Plot
# =====================================
fig, ax = plt.subplots(
    figsize=(10, 5)
)

line, = ax.plot(
    [],
    [],
    lw=1
)

peak_line, = ax.plot(
    [],
    [],
    lw=1
)

peak_spectrum = np.zeros(
    DISPLAY_BINS,
    dtype=np.float32
)

ax.set_title(
    "Live FFT Spectrum"
)

ax.set_xlabel(
    "Frequency (Hz)"
)

ax.set_ylabel(
    "Magnitude"
)

ax.set_xlim(
    0,
    SAMPLING_RATE / 2
)

ax.set_ylim(
    0,
    1
)

ax.grid(True)

canvas = FigureCanvasTkAgg(
    fig,
    master=root
)

canvas.get_tk_widget().pack(
    fill="both",
    expand=True
)

# =====================================
# Plot Update Loop
# =====================================
def update_plot():

    global peak_spectrum

    if running:

        with fft_lock:
            fft_copy = fft_data.copy()
            fft_copy = fft_copy[:DISPLAY_BINS]

        if peak_hold_var.get():

            peak_spectrum = np.maximum(
                peak_spectrum,
                fft_copy
            )

            peak_line.set_data(
                freq_axis,
                peak_spectrum
            )

        else:

            peak_spectrum[:] = 0

            peak_line.set_data(
                [],
                []
            )

        line.set_data(
            freq_axis,
            fft_copy
        )

        global max_display_mag

        peak_mag = np.max(fft_copy)

        if peak_hold_var.get():
            peak_mag = max(
                peak_mag,
                np.max(peak_spectrum)
            )

        if peak_mag > max_display_mag:
            max_display_mag = peak_mag * 1.1

        ax.set_ylim(
            0,
            max_display_mag
        )

        canvas.draw_idle()

    root.after(
        10,
        update_plot
    )

# =====================================
# Start / Stop Handling
# =====================================
def start_stream():

    global serial_thread
    global running

    port = port_var.get()

    if not port:

        messagebox.showwarning(
            "Warning",
            "Select a COM port"
        )

        return

    stop_event.clear()

    running = True

    serial_thread = threading.Thread(
        target=serial_reader,
        args=(port,),
        daemon=True
    )

    serial_thread.start()

    start_btn.config(
        text="Stop",
        command=stop_stream
    )

    print("Streaming started")


def stop_stream():

    global running
    global ser

    running = False

    stop_event.set()

    if ser and ser.is_open:

        try:
            ser.cancel_read()
        except:
            pass

        try:
            ser.close()
        except:
            pass

    if (
        serial_thread
        and serial_thread.is_alive()
    ):
        serial_thread.join(
            timeout=2
        )

    start_btn.config(
        text="Start",
        command=start_stream
    )

    print("Streaming stopped")


start_btn.config(
    command=start_stream
)

# =====================================
# Clean Shutdown
# =====================================
def on_close():

    global ser

    print(
        "Shutting down application..."
    )

    stop_event.set()

    if ser and ser.is_open:

        try:
            ser.cancel_read()
        except:
            pass

        try:
            ser.close()
        except:
            pass

    if (
        serial_thread
        and serial_thread.is_alive()
    ):
        serial_thread.join(
            timeout=2
        )

    root.quit()
    root.destroy()


root.protocol(
    "WM_DELETE_WINDOW",
    on_close
)

# =====================================
# Initialize
# =====================================
refresh_ports()

update_plot()

root.mainloop()