/* INFO: Light theme tokens. Every theme sets the full token set (see css/index.css). */
const rootCss = document.querySelector(':root')

const lightTokens = {
  '--background': '#F2F4F3',
  '--card': '#FFFFFF',
  '--border': '#E2E6E4',
  '--font': '#1B201E',
  '--desc': '#5C6562',
  '--icon': '#6F7875',
  /* INFO: Accent darkened from #0E8A78 so accent-coloured text clears 4.5:1 on the card (5.04)
           and on the page background (4.56); the soft tint is derived from the same colour */
  '--accent': '#0C7D6D',
  '--accent-soft': 'rgb(12 125 109 / 12%)',
  '--on-accent': '#FFFFFF',
  '--status-ok': '#2F7D46',
  '--status-partial': '#9A7A16',
  '--status-fail': '#B3362F',
  '--status-unknown': '#6F7875',
  '--button': '#DDE2E0',
  '--button-enabled': '#0C7D6D',
  '--switch-knob': '#7A827F',
  '--desktop-navbar': '#FFFFFF',
  '--card-shadow': '0 1px 2px rgb(16 24 22 / 6%)'
}

export function setLight(chooseSet) {
  Object.entries(lightTokens).forEach(([token, value]) => rootCss.style.setProperty(token, value))

  if (chooseSet) setData('light')
}

function setData(mode) {
  localStorage.setItem('/@@TAG@@/theme', mode)

  return mode
}
