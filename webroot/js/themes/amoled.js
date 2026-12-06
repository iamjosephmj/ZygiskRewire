/* INFO: AMOLED theme tokens. Every theme sets the full token set (see css/index.css). */
const rootCss = document.querySelector(':root')

const amoledTokens = {
  '--background': '#000000',
  '--card': '#101413',
  '--border': '#1C2221',
  '--font': '#D9DEDC',
  '--desc': '#8B9591',
  '--icon': '#6F7976',
  '--accent': '#45C9B3',
  '--accent-soft': 'rgb(69 201 179 / 18%)',
  '--on-accent': '#06100E',
  '--status-ok': '#4CBB6A',
  '--status-partial': '#D4A72C',
  '--status-fail': '#E5534B',
  '--status-unknown': '#8A938F',
  '--button': '#171D1C',
  '--button-enabled': '#45C9B3',
  '--switch-knob': '#8B9591',
  '--desktop-navbar': '#101413',
  '--card-shadow': 'none'
}

export function setAmoled(chooseSet) {
  Object.entries(amoledTokens).forEach(([token, value]) => rootCss.style.setProperty(token, value))

  if (chooseSet) setData('amoled')
}

function setData(mode) {
  localStorage.setItem('/@@TAG@@/theme', mode)

  return mode
}
