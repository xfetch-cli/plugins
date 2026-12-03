<h1 align="center">
<img src="https://raw.githubusercontent.com/xfetch-cli/assets/main/logo/banner/xfetch.svg" width="30%" alt="XFetch banner" />Plugins</h1>

<p>
  Official plugins for <strong>xfetch</strong> live in this repository. Each plugin is a
  standalone executable that communicates with the core binary over stdin/stdout using
  the JSON plugin protocol.
</p>

<p>
  Keeping plugins outside the core repository allows the plugin ecosystem to evolve
  independently while preserving the same installation and runtime model.
</p>

<p><strong>Admin:</strong> Plugins using <code>xfetch-plugin-api</code> 0.3.2 answer admin <code>describe</code> requests automatically.</p>

<h2>Install a Plugin</h2>

<p>From the default remote repository:</p>

<pre><code>xfetch plugin install animate-logo</code></pre>

<p>
  By default, <code>xfetch plugin install &lt;name&gt;</code> fetches plugins from
  <code>https://github.com/xfetch-cli/plugins.git</code>.
</p>

<h2>Available Plugins</h2>

<table>
  <thead>
    <tr>
      <th>Plugin</th>
      <th>Description</th>
    </tr>
  </thead>
  <tbody>
    <tr>
      <td><code>animate-logo</code></td>
      <td>Animated ASCII logos with sweep, wave, rainbow, sparkle, breathing, and frame modes.</td>
    </tr>
    <tr>
      <td><code>banner</code></td>
      <td>Prints a Chinese/Japanese proverb banner under or above the ASCII logo; requires a CJK-capable terminal font.</td>
    </tr>
    <tr>
      <td><code>banner-text</code></td>
      <td>Emits text lines from a file or literal argument; works with image logos.</td>
    </tr>
    <tr>
      <td><code>chocolatey</code></td>
      <td>Counts packages installed via Chocolatey (Windows package manager).</td>
    </tr>
    <tr>
      <td><code>docker</code></td>
      <td>Displays Docker container statistics using the local Docker CLI.</td>
    </tr>
    <tr>
      <td><code>gauges</code></td>
      <td>Renders memory, swap, disk and battery usage as progress bars.</td>
    </tr>
    <tr>
      <td><code>github-stats</code></td>
      <td>Displays GitHub user statistics such as stars, repos, pull requests, and followers.</td>
    </tr>
    <tr>
      <td><code>langs</code></td>
      <td>Shows the languages of a GitHub repository or aggregates a user/org with brand colors.</td>
    </tr>
    <tr>
      <td><code>display-resolution</code></td>
      <td>Displays monitor resolution and refresh rate.</td>
    </tr>
    <tr>
      <td><code>music-player</code></td>
      <td>Displays the currently playing track from MPD and/or Spotify.</td>
    </tr>
    <tr>
      <td><code>temperature</code></td>
      <td>CPU/SoC temperature module, reading the kernel thermal zones (Linux).</td>
    </tr>
    <tr>
      <td><code>theme-detection</code></td>
      <td>Detects and displays current GTK and KDE Plasma theme settings.</td>
    </tr>
    <tr>
      <td><code>theme-manager</code></td>
      <td>Browse, search, install, and inspect xfetch themes from the remote registry.</td>
    </tr>
    <tr>
      <td><code>timezone</code></td>
      <td>Displays current time, date, and timezone information.</td>
    </tr>
    <tr>
      <td><code>user-info</code></td>
      <td>Displays user account information (name, UID, GID, home, shell, groups).</td>
    </tr>
    <tr>
      <td><code>weather</code></td>
      <td>Displays current weather conditions.</td>
    </tr>
    <tr>
      <td><code>wasm-crypto</code></td>
      <td>Live crypto spot prices (BTC, ETH, ...) fetched through the sandboxed HTTP host call.</td>
    </tr>
    <tr>
      <td><code>wasm-ip-geo</code></td>
      <td>Public IP, location, network and timezone from ipapi.co (Python component).</td>
    </tr>
    <tr>
      <td><code>wasm-pacman</code></td>
      <td>Repository vs AUR package counts from the local pacman database (Go).</td>
    </tr>
    <tr>
      <td><code>wasm-proc</code></td>
      <td>Load average, memory usage and uptime read from <code>/proc</code> (freestanding C).</td>
    </tr>
  </tbody>
</table>

<p>
  The <code>wasm-*</code> plugins ship sandboxed WebAssembly artifacts and
  manifest-declared capabilities; see
  <a href="https://github.com/xfetch-cli/xfetch/blob/main/docs/WASM.md">xfetch/docs/WASM.md</a>.
</p>

<p>
  See <a href="./docs/compatibility.md">Platform Compatibility</a> for which
  plugins work on Linux, macOS and Windows.
</p>

<h2>Developing Locally</h2>

<p>
  This repository is a Cargo workspace, so you can build every plugin together:
</p>

<pre><code class="language-bash">cargo test --workspace</code></pre>

<p>
  Official plugin implementations are grouped under the repository folder
  <code>plugins/&lt;name&gt;</code>, which keeps the root clean as the ecosystem grows.
</p>

<p>
  The shared wire protocol used by the core and plugins is maintained in
  <a href="https://github.com/xfetch-cli/api">xfetch-cli/api</a>.
</p>

<h2>Installed Binary Directory</h2>

<ul>
  <li><strong>Linux/macOS:</strong> <code>~/.config/xfetch/plugins/</code></li>
  <li><strong>Windows:</strong> <code>%APPDATA%/xfetch/plugins/</code></li>
</ul>

<h2>Authoring Plugins</h2>

<p>
  See <a href="./docs/README.md">docs/README.md</a> for the protocol specification,
  naming conventions, testing workflow, and contribution guidelines for new plugins.
</p>

<h2>Licensing</h2>

<p>
  The code authored by xscriptor in this repository is GPL-3.0-only. Addons
  and additional functionality contributed by other developers may use their
  own licenses; see <a href="./ADDON-LICENSING.md">ADDON-LICENSING.md</a>.
</p>
