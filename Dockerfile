ARG regina_url_prefix=https://sourceforge.net/projects/regina-rexx/files/regina-rexx/3.9.5
ARG regina_bin_deb=regina-rexx_3.9.5-2_amd64-Debian-11.deb
ARG regina_lib_deb=libregina3_3.9.5-2_amd64-Debian-11.deb
ARG regina_dev_deb=libregina3-dev_3.9.5-2_amd64-Debian-11.deb

# worlds-host runs a program with Regina's library, and reports its lines on the calls pipe.
# It is compiled here, so the image itself has no C compiler.
FROM ubuntu:22.04@sha256:962f6cadeae0ea6284001009daa4cc9a8c37e75d1f5191cf0eb83fe565b63dd7 AS host
ARG regina_url_prefix
ARG regina_lib_deb
ARG regina_dev_deb
RUN apt-get update                                                         && \
    apt-get install -y curl gcc libc6-dev                                  && \
    curl -sLk ${regina_url_prefix}/${regina_lib_deb} > ./${regina_lib_deb} && \
    curl -sLk ${regina_url_prefix}/${regina_dev_deb} > ./${regina_dev_deb} && \
    apt-get install -y ./${regina_lib_deb} ./${regina_dev_deb}
COPY host/worlds-host.c /worlds-host.c
RUN gcc -O2 -Wall -o /usr/local/bin/worlds-host /worlds-host.c -lregina

FROM ubuntu:22.04@sha256:962f6cadeae0ea6284001009daa4cc9a8c37e75d1f5191cf0eb83fe565b63dd7
ARG regina_url_prefix
ARG regina_bin_deb
ARG regina_lib_deb

# Coreutils assumed installed
# jq required
# Regina binary and library required
RUN apt-get update                                                         && \
    apt-get install -y curl jq                                             && \
    curl -sLk ${regina_url_prefix}/${regina_lib_deb} > ./${regina_lib_deb} && \
    curl -sLk ${regina_url_prefix}/${regina_bin_deb} > ./${regina_bin_deb} && \
    apt-get install -y ./${regina_lib_deb}                                 && \
    apt-get install -y ./${regina_bin_deb}                                 && \
    apt-get purge --auto-remove -y                                         && \
    apt-get clean                                                          && \
    rm -rf /var/lib/apt/lists/*

COPY --from=host /usr/local/bin/worlds-host /usr/local/bin/worlds-host
COPY . /opt/test-runner
WORKDIR /opt/test-runner
ENTRYPOINT ["/opt/test-runner/bin/run.sh"]
