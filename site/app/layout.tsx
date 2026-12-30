import type { Metadata } from "next";
import "./globals.css";

export const metadata: Metadata = {
  title: "JitterLab — Every packet accounted for",
  description:
    "A C++17 / Linux UDP diagnostics engine that reproduces network impairment, measures it honestly, and proves it with evidence.",
  metadataBase: new URL("https://aman-ali07.github.io/JitterLab/"),
  openGraph: {
    title: "JitterLab — Every packet accounted for",
    description:
      "C++17 Linux UDP diagnostics: seeded loss, jitter and reorder; a bounded playout buffer; self-validating reports.",
    type: "website",
    images: [{ url: "logo.svg", width: 1280, height: 360, alt: "JitterLab" }],
  },
  twitter: {
    card: "summary_large_image",
    title: "JitterLab — Every packet accounted for",
    description:
      "C++17 Linux UDP diagnostics: seeded loss, jitter and reorder; a bounded playout buffer; self-validating reports.",
    images: ["logo.svg"],
  },
};

export default function RootLayout({
  children,
}: Readonly<{ children: React.ReactNode }>) {
  return (
    <html lang="en">
      <head>
        <link rel="preconnect" href="https://fonts.googleapis.com" />
        <link rel="preconnect" href="https://fonts.gstatic.com" crossOrigin="anonymous" />
        <link
          href="https://fonts.googleapis.com/css2?family=Instrument+Sans:ital,wght@0,400;0,500;0,600;0,700;1,400&family=JetBrains+Mono:wght@400;500;600&display=swap"
          rel="stylesheet"
        />
      </head>
      <body>{children}</body>
    </html>
  );
}
