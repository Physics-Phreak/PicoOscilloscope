# =====================================
# RP2040 Oscilloscope GUI
# Vibe-coded using ChatGPT
# =====================================


import threading
import serial
import serial.tools.list_ports
import numpy as np
import tkinter as tk
from tkinter import ttk, messagebox
from collections import deque
import matplotlib
matplotlib.use("TkAgg")
from matplotlib.backends.backend_tkagg import FigureCanvasTkAgg
import matplotlib.pyplot as plt

# =====================================
# Configuration
# =====================================
BAUD_RATE = 2000000
READ_CHUNK = 8192
BUFFER_MAX_SAMPLES = 2_000_000
SAMPLING_RATE = 100000  # 100kHz sampling rate, 10uS between samples

# =====================================
# Globals
# =====================================
data_buffer = deque(maxlen=BUFFER_MAX_SAMPLES)
buffer_lock = threading.Lock()
stop_event = threading.Event()
serial_thread = None
ser = None
running = False


# =====================================
# Serial Reader Thread
# =====================================
def serial_reader(port):
    global ser

    try:
        ser = serial.Serial(port, BAUD_RATE, timeout=0.1)
    except Exception as e:
        messagebox.showerror("Serial Error", str(e))
        return

    leftover = b""

    while not stop_event.is_set():
        try:
            raw = ser.read(READ_CHUNK)
            if not raw:
                continue

            raw = leftover + raw

            if len(raw) % 2 != 0:
                leftover = raw[-1:]
                raw = raw[:-1]
            else:
                leftover = b""

            samples = np.frombuffer(raw, dtype=np.uint8)

            with buffer_lock:
                data_buffer.extend(samples)

        except serial.SerialException:
            break

    if ser and ser.is_open:
        ser.close()

    print("Serial thread exited cleanly")


# =====================================
# GUI Setup
# =====================================
root = tk.Tk()
root.title("RP2040 Oscilloscope")
root.geometry("900x600")

# ===== Top Controls =====
control_frame = ttk.Frame(root)
control_frame.pack(fill="x", padx=10, pady=5)

# COM Port Dropdown
port_var = tk.StringVar()
port_menu = ttk.Combobox(control_frame, textvariable=port_var, width=15)
port_menu.pack(side="left", padx=5)

def refresh_ports():
    ports = [p.device for p in serial.tools.list_ports.comports()]
    port_menu["values"] = ports
    if ports:
        port_var.set(ports[0])

refresh_btn = ttk.Button(control_frame, text="Refresh Ports", command=refresh_ports)
refresh_btn.pack(side="left", padx=5)

# Start/Stop Button
start_btn = ttk.Button(control_frame, text="Start")
start_btn.pack(side="left", padx=5)

# Clear Buffer Button
def clear_buffer():
    with buffer_lock:
        data_buffer.clear()

clear_btn = ttk.Button(control_frame, text="Clear Buffer", command=clear_buffer)
clear_btn.pack(side="left", padx=5)

# Slider for number of displayed points
points_var = tk.IntVar(value=2000)

slider_label = ttk.Label(root, text="Displayed Points")
slider_label.pack()

slider = ttk.Scale(
    root,
    from_=100, # 1mS
    to=200_000, # 2sec
    orient="horizontal",
    variable=points_var
)
slider.pack(fill="x", padx=10, pady=5)

# =====================================
# Matplotlib Setup
# =====================================
fig, ax = plt.subplots(figsize=(8, 4))
line, = ax.plot([], [], lw=1)
ax.set_ylim(0, 3.3)
ax.set_xlim(0, 2000)
ax.set_title("Live ADC Stream")
ax.set_ylabel("ADC Value")

canvas = FigureCanvasTkAgg(fig, master=root)
canvas.get_tk_widget().pack(fill="both", expand=True)


# =====================================
# Downsampling
# =====================================
def downsample(data, target_points):
    if len(data) <= target_points:
        return data

    factor = len(data) // target_points
    trimmed = data[:factor * target_points]
    reshaped = trimmed.reshape(-1, factor)
    return reshaped.mean(axis=1)


# =====================================
# Plot Update Loop
# =====================================
def update_plot():
    if running:
        with buffer_lock:
            data = np.array(data_buffer)

        if len(data) > 0:
            points = points_var.get()
            data = data[-points:]  # grab extra for smoother decimation
            data_ds = downsample(data, points)
            data_ds = data_ds * (3.3 / 255.0)

            t_ms = np.arange(len(data_ds)) * 1000 / 100_000 #100kHz
            line.set_data(t_ms, data_ds)
            ax.set_xlim(t_ms[0], t_ms[-1])
            ax.set_xlabel("Time (ms)")

            canvas.draw_idle()

    root.after(30, update_plot)


# =====================================
# Start / Stop Handling
# =====================================
def start_stream():
    global serial_thread, running

    port = port_var.get()
    if not port:
        messagebox.showwarning("Warning", "Select a COM port")
        return

    stop_event.clear()
    running = True
    serial_thread = threading.Thread(target=serial_reader, args=(port,), daemon=True)
    serial_thread.start()

    start_btn.config(text="Stop", command=stop_stream)
    print("Streaming started")


def stop_stream():
    global running, ser

    running = False
    stop_event.set()

    # Force break blocking read
    if ser and ser.is_open:
        try:
            ser.cancel_read()  # Windows safe interrupt
        except:
            pass
        ser.close()

    if serial_thread and serial_thread.is_alive():
        serial_thread.join(timeout=2)

    start_btn.config(text="Start", command=start_stream)
    print("Streaming stopped")


start_btn.config(command=start_stream)

# =====================================
# Clean Shutdown
# =====================================
def on_close():
    print("Shutting down application...")

    stop_event.set()

    if ser and ser.is_open:
        try:
            ser.cancel_read()
        except:
            pass
        ser.close()

    if serial_thread and serial_thread.is_alive():
        serial_thread.join(timeout=2)

    root.quit()
    root.destroy()


root.protocol("WM_DELETE_WINDOW", on_close)

# =====================================
# Initialize
# =====================================
refresh_ports()
update_plot()
root.mainloop()
