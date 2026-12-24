class Duop < Formula
  desc "Ultra-fast zero-libc dual-pane TUI file manager (static ~380 KB ELF)"
  homepage "https://github.com/BlackKostia/duop"
  url "https://github.com/BlackKostia/duop/archive/refs/tags/v3.0.0.tar.gz"
  # url and sha256 are written by scripts/release_checksums.sh once the tag is published
  sha256 "9d2aac3a24ba7947f5ce44a8694877dbd0e3c1a7a1275b967a75c6fad5e3eac4"
  license "MIT"
  head "https://github.com/BlackKostia/duop.git", branch: "main"

  depends_on "make" => :build
  depends_on "python@3" => :build
  depends_on :linux

  on_intel do
    depends_on "binutils" => :build
    depends_on "gcc" => :build
  end

  on_arm do
    depends_on "binutils" => :build
    depends_on "llvm" => :build
  end

  def install
    # v3.0.0 with gcc >= 15; newer versions do not need it
    nowarn = "-Wno-unterminated-string-initialization"
    if Hardware::CPU.arm?
      system "make", "release", "ARCH=aarch64", "AS=as", "LD=ld", "WERROR=", "CC=clang #{nowarn}"
    else
      system "make", "release", "ARCH=x86_64", "WERROR=", "CC=gcc #{nowarn}"
    end
    bin.install "duop"
    pkgshare.install "scripts/duop-cd.sh"
    (pkgshare/"layouts").install Dir["layouts/*.layout"]
    (pkgshare/"lang").install Dir["lang/*.lang"]
  end

  test do
    assert_match "Duop", shell_output("#{bin}/duop --version")
  end
end
