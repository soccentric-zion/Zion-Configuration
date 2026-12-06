// Product mark: a board outline with one trace, drawn inline so it themes
// with currentColor and needs no image file.

const NS = 'http://www.w3.org/2000/svg';

export function LogoMark({ size = 26 } = {}) {
  const svg = document.createElementNS(NS, 'svg');
  svg.setAttribute('viewBox', '0 0 32 32');
  svg.setAttribute('width', String(size));
  svg.setAttribute('height', String(size));
  svg.setAttribute('class', 'logo-mark');
  svg.setAttribute('aria-hidden', 'true');
  svg.innerHTML = `
    <rect x="1" y="1" width="30" height="30" rx="7" fill="var(--brand)"/>
    <rect x="7" y="7" width="18" height="18" rx="3" fill="none" stroke="var(--brand-ink)" stroke-width="2"/>
    <path d="M11 12h10l-10 8h10" fill="none" stroke="var(--brand-ink)" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"/>
    <g fill="var(--brand-ink)"><rect x="3" y="11" width="3" height="2" rx="1"/><rect x="3" y="19" width="3" height="2" rx="1"/><rect x="26" y="11" width="3" height="2" rx="1"/><rect x="26" y="19" width="3" height="2" rx="1"/></g>`;
  return svg;
}

export const PRODUCT_NAME = 'Zion WebConfig';
