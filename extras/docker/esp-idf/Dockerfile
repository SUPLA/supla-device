FROM ubuntu:26.04
LABEL maintainer="Krzysztof Lewandowski <krzysiek@supla.org>"

# Install required packages
RUN apt update && \
    DEBIAN_FRONTEND=noninteractive TZ=Etc/UTC apt install -y tzdata && \
    apt install -y git wget flex bison gperf python3 python3-pip \
        python3-setuptools cmake ninja-build ccache libffi-dev libssl-dev \
        dfu-util libusb-1.0-0 python-is-python3 gcc make libncurses-dev \
        python3-venv

# Setup workdir
RUN mkdir supla
WORKDIR /supla

# Download and install ESP-IDF
ARG IDF_TARGETS=esp32
RUN mkdir esp && \
    cd esp && \
    git clone --recursive https://github.com/espressif/esp-idf.git && \
    cd esp-idf && \
    ./install.sh "${IDF_TARGETS}" && \
    rm -rf "${IDF_TOOLS_PATH:-$HOME/.espressif}/dist"

# Download supla-device
RUN git clone --recursive https://github.com/SUPLA/supla-device.git && \
      mkdir projects
WORKDIR /supla/projects

ENV SUPLA_DEVICE_PATH="/supla/supla-device"
ENV ESP_TOOLSET="esp32"
RUN echo "source /supla/esp/esp-idf/export.sh" >> ~/.bashrc
