class Duop < Formula
  desc "Ultra-fast zero-libc dual-pane TUI file manager (static ~520 KB ELF)"
  homepage "https://github.com/BlackKostia/duop"
  url "https://github.com/BlackKostia/duop/archive/refs/tags/v3.9.0.tar.gz"
  # url and sha256 are written by scripts/release_checksums.sh once the tag is published
  sha256 "69244ce543f8442b3ff32c3899440c1f1b5b152ad9ed4b016207c452b5354900"
  license "MIT"
  head "https://github.com/BlackKostia/duop.git", branch: "main"

  depends_on "make" => :build
  depends_on "python@3" => :build
  depends_on :linux

  on_arm do
    depends_on "binutils" => :build
    depends_on "llvm" => :build
  end

  on_intel do
    depends_on "binutils" => :build
    depends_on "gcc" => :build
  end

  def install
    if Hardware::CPU.arm?
      system "make", "release", "ARCH=aarch64", "AS=as", "LD=ld", "WERROR="
    else
      system "make", "release", "ARCH=x86_64", "WERROR="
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
